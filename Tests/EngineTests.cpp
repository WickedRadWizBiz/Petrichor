// Physics and behaviour tests for the Petrichor engine. No framework, no JUCE: build and run
//   cmake -B build -DPETRICHOR_ENGINE_ONLY=ON && cmake --build build && ./build/PetrichorTests

#define _USE_MATH_DEFINES // M_PI on MSVC
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>
#include <complex>
#include <cstdio>
#include <functional>
#include <vector>

#include "../Source/DSP/PetrichorEngine.h"
#include "../Source/DSP/PianoModel.h"
#include "HostTests.h"

// The embedded Piano I model blob (Tools/BinToCpp.cpp), read by the PianoModel tests.
namespace petrichor { namespace data { extern const std::uint32_t pianoModelWords[]; extern const std::size_t pianoModelBytes; } }

using namespace petrichor;

namespace
{
int failures = 0, checks = 0;

#define CHECK(cond, ...)                                                    \
    do {                                                                    \
        ++checks;                                                           \
        if (! (cond)) {                                                     \
            ++failures;                                                     \
            std::printf ("  FAIL %s:%d  %s  -- ", __FILE__, __LINE__, #cond); \
            std::printf (__VA_ARGS__);                                      \
            std::printf ("\n");                                             \
        }                                                                   \
    } while (0)

constexpr double kFs = 48000.0;

//==============================================================================
void fft (std::vector<std::complex<double>>& a)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap (a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const double ang = -2.0 * M_PI / (double) len;
        const std::complex<double> wl (std::cos (ang), std::sin (ang));
        for (size_t i = 0; i < n; i += len)
        {
            std::complex<double> w (1.0);
            for (size_t k = 0; k < len / 2; ++k)
            {
                const auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

/** Hann-windowed magnitude spectrum of x[start, start + n). */
std::vector<double> magnitudeSpectrum (const std::vector<float>& x, size_t start, size_t n)
{
    std::vector<std::complex<double>> a (n);
    for (size_t i = 0; i < n; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos (2.0 * M_PI * (double) i / (double) n);
        a[i] = (start + i < x.size() ? x[start + i] : 0.0f) * w;
    }
    fft (a);
    std::vector<double> m (n / 2);
    for (size_t i = 0; i < n / 2; ++i) m[i] = std::abs (a[i]);
    return m;
}

double centroidHz (const std::vector<double>& mag, double fs, size_t n)
{
    double num = 0.0, den = 0.0;
    for (size_t i = 1; i < mag.size(); ++i)
    {
        const double p = mag[i] * mag[i];
        num += p * (double) i * fs / (double) n;
        den += p;
    }
    return den > 0.0 ? num / den : 0.0;
}

/** Frequency of the strongest bin in [loHz, hiHz], refined by parabolic interpolation. */
double peakHz (const std::vector<double>& mag, double fs, size_t n, double loHz, double hiHz)
{
    const size_t lo = (size_t) (loHz * (double) n / fs), hi = std::min (mag.size() - 2, (size_t) (hiHz * (double) n / fs));
    size_t best = lo;
    for (size_t i = lo; i <= hi; ++i) if (mag[i] > mag[best]) best = i;
    const double a = std::log (mag[best - 1] + 1e-30), b = std::log (mag[best] + 1e-30), c = std::log (mag[best + 1] + 1e-30);
    const double offset = 0.5 * (a - c) / (a - 2.0 * b + c);
    return ((double) best + offset) * fs / (double) n;
}

double energy (const std::vector<float>& x, size_t from, size_t to)
{
    double e = 0.0;
    for (size_t i = from; i < std::min (to, x.size()); ++i) e += (double) x[i] * x[i];
    return e;
}

EngineParams dryParams()
{
    EngineParams p;
    p.windSpeedMs = 0.0f;
    p.windAir = 0.0f;
    p.rainLevel = 0.0f;
    p.rainRateMMh = 0.0f;
    p.rumbleMix = 0.0f;
    p.crackLevel = 0.0f;
    p.airAbsorption = 0.0f;
    p.unisonCents = 0.0f;
    p.stereoWidth = 0.0f;
    p.masterDb = 0.0f;
    return p;
}

/** Renders the engine, calling events(sampleIndex) at each block boundary. */
void render (PetrichorEngine& e, double seconds, std::vector<float>& left, std::vector<float>& right,
             const std::function<void (size_t)>& events = {})
{
    const size_t total = (size_t) (seconds * e.getSampleRate());
    left.assign (total, 0.0f);
    right.assign (total, 0.0f);
    constexpr size_t block = 128;
    for (size_t pos = 0; pos < total; pos += block)
    {
        if (events) events (pos);
        const int n = (int) std::min (block, total - pos);
        e.process (left.data() + pos, right.data() + pos, n);
    }
}

std::vector<float> mono (const std::vector<float>& l, const std::vector<float>& r)
{
    std::vector<float> m (l.size());
    for (size_t i = 0; i < l.size(); ++i) m[i] = 0.5f * (l[i] + r[i]);
    return m;
}

//==============================================================================
void testMarshallPalmer()
{
    std::printf ("Marshall-Palmer drop size distribution\n");
    CHECK (std::abs (atmos::marshallPalmerLambda (1.0f) - 4.1f) < 1e-4f, "Lambda(1) = %f", atmos::marshallPalmerLambda (1.0f));
    CHECK (std::abs (atmos::marshallPalmerLambda (10.0f) - 2.5280f) < 1e-3f, "Lambda(10) = %f", atmos::marshallPalmerLambda (10.0f));
    CHECK (atmos::dropNumberFlux (50.0f) > atmos::dropNumberFlux (5.0f), "flux must grow with R");

    // Sampled diameters follow the flux-weighted spectrum N(D) v_T(D).
    const float R = 20.0f, lambda = atmos::marshallPalmerLambda (R);
    double num = 0.0, den = 0.0;
    for (float d = atmos::kMinDropMM; d <= atmos::kMaxDropMM; d += 0.001f)
    {
        const double w = std::exp (-lambda * d) * atmos::terminalVelocity (d);
        num += w * d;
        den += w;
    }
    const double expected = num / den;

    Rng rng (42);
    double mean = 0.0;
    const int n = 200000;
    for (int i = 0; i < n; ++i) mean += atmos::sampleImpactDiameter (lambda, rng);
    mean /= n;
    CHECK (std::abs (mean - expected) < 0.01 * expected, "mean D %.4f vs %.4f", mean, expected);
    std::printf ("  R=20 mm/h: Lambda=%.3f /mm, flux-weighted mean D=%.3f mm (sampled %.3f)\n", lambda, expected, mean);
}

void testTerminalVelocity()
{
    std::printf ("Terminal velocity and advection\n");
    const float v2 = atmos::terminalVelocity (2.0f);
    CHECK (std::abs (v2 - 6.535f) < 0.01f, "v_T(2mm) = %f", v2);
    CHECK (atmos::terminalVelocity (1.0f) < v2 && v2 < atmos::terminalVelocity (4.0f), "monotonic");
    CHECK (atmos::terminalVelocity (8.0f) <= atmos::kMaxTerminalVelocity, "capped");
    CHECK (std::abs (atmos::impactSpeed (3.0f, 4.0f) - 5.0f) < 1e-5f, "vector sum");
}

void testStrouhal()
{
    std::printf ("Strouhal / obstacle mapping\n");
    CHECK (std::abs (atmos::strouhalFrequency (10.0f, 0.005f) - 400.0f) < 1e-3f, "f = St U / L");
    const float lowL = atmos::noteObstacleLength (27.5f), highL = atmos::noteObstacleLength (4186.0f);
    CHECK (lowL > highL, "low keys are larger obstacles");
    const float fLow = atmos::strouhalFrequency (10.0f, lowL), fHigh = atmos::strouhalFrequency (10.0f, highL);
    std::printf ("  U=10 m/s: A0 LFO corner %.3f Hz, C8 LFO corner %.2f Hz\n", fLow, fHigh);
    CHECK (fLow < 0.3f && fHigh > 10.0f, "brooding bass, volatile treble");
}

void testAbsorption()
{
    std::printf ("Atmospheric absorption\n");
    const float x = 800.0f;
    const float l1 = -std::log (atmos::absorptionGain (1000.0f, x)), l2 = -std::log (atmos::absorptionGain (2000.0f, x));
    CHECK (std::abs (l2 / l1 - 4.0f) < 1e-3f, "alpha ~ f^2 (ratio %f)", l2 / l1);
    CHECK (atmos::absorptionCascadeCutoff (100.0f, 4) > atmos::absorptionCascadeCutoff (1000.0f, 4), "cutoff falls with distance");
    CHECK (atmos::velocityToDistance (127.0f, 1000.0f) == 0.0f, "V=127 is overhead");
    CHECK (std::abs (atmos::velocityToDistance (1.0f, 1000.0f) - 1000.0f) < 1e-3f, "V=1 is farthest");

    // The 4-pole cascade tracks the Gaussian exp(-alpha f^2 x) at low frequencies.
    const float fc = atmos::absorptionCascadeCutoff (x, 4);
    for (float f : { 200.0f, 500.0f, 1000.0f })
    {
        const float cascade = std::pow (1.0f + (f / fc) * (f / fc), -2.0f);
        const float exact = atmos::absorptionGain (f, x);
        CHECK (std::abs (20.0f * std::log10 (cascade / exact)) < 1.0f, "cascade %.3f vs exact %.3f at %.0f Hz", cascade, exact, f);
    }
}

void testKolmogorovSpectrum()
{
    std::printf ("Kolmogorov turbulence (-5/3)\n");
    KolmogorovNoise k;
    k.reset (1234);
    const double tickRate = 1000.0, fc = 5.0;
    const size_t n = 1 << 20;
    std::vector<float> x (n);
    double var = 0.0;
    for (size_t i = 0; i < n; ++i)
    {
        x[i] = k.advance ((float) fc, (float) (1.0 / tickRate));
        var += (double) x[i] * x[i];
    }
    var /= (double) n;
    CHECK (std::abs (var - 1.0) < 0.15, "variance %f", var);

    // Welch PSD
    const size_t seg = 1 << 14;
    std::vector<double> psd (seg / 2, 0.0);
    int segments = 0;
    for (size_t s = 0; s + seg <= n; s += seg / 2, ++segments)
    {
        const auto m = magnitudeSpectrum (x, s, seg);
        for (size_t i = 0; i < m.size(); ++i) psd[i] += m[i] * m[i];
    }

    // Least-squares slope of log P vs log f over the inertial range [1.5 fc, 8 fc].
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    int count = 0;
    for (size_t i = 1; i < psd.size(); ++i)
    {
        const double f = (double) i * tickRate / (double) seg;
        if (f < 1.5 * fc || f > 8.0 * fc) continue;
        const double lx = std::log10 (f), ly = std::log10 (psd[i] / segments);
        sx += lx; sy += ly; sxx += lx * lx; sxy += lx * ly; ++count;
    }
    const double slope = (count * sxy - sx * sy) / (count * sxx - sx * sx);
    std::printf ("  variance %.3f, inertial-range slope %.3f (target -1.667)\n", var, slope);
    CHECK (std::abs (slope - (-5.0 / 3.0)) < 0.25, "slope %f", slope);

    // Below the corner the spectrum is flat (von Karman energy-containing range).
    auto band = [&] (double lo, double hi) {
        double sum = 0; int c = 0;
        for (size_t i = 1; i < psd.size(); ++i) { const double f = (double) i * tickRate / (double) seg; if (f >= lo && f <= hi) { sum += psd[i]; ++c; } }
        return sum / std::max (c, 1);
    };
    const double flatRatio = band (0.05 * fc, 0.15 * fc) / band (0.2 * fc, 0.4 * fc);
    CHECK (flatRatio > 0.6 && flatRatio < 1.7, "flat below corner, ratio %f", flatRatio);
}

/** Piano I's model at a key and MIDI velocity, as the voice plays it: the nearest anchor transposed,
    the velocity's crossfade (B20: one layer, or two layers each from its own onset), the onset. Each mode's
    frequency (Hz, x a4/440), decay (1/s), L/R amplitude (the parts' sum) and partial; each part's amplitudes
    and first sample's model time. */
struct ModelNote
{
    std::vector<double> freq, decay;
    std::vector<std::complex<double>> left, right;
    std::vector<int> partial;
    double onsetSeconds = 0.0;   // the first sample's model time (the crossfade's pivot, rounded up to the sample grid)
    int parts = 1;
    std::vector<std::complex<double>> partLeft[2], partRight[2];
    double partOnset[2] {};      // each part's first sample's model time

    /** Sum Re(A e^(lambda t)) over the modes and the parts that have started by model time t, L and R. */
    void synth (double t, std::complex<double>& l, std::complex<double>& r) const
    {
        l = r = 0.0;
        for (int q = 0; q < parts; ++q)
        {
            if (t < partOnset[q] - 0.5 / kFs)
                continue;
            for (size_t i = 0; i < freq.size(); ++i)
            {
                const auto e = std::exp (std::complex<double> (-decay[i], 2.0 * M_PI * freq[i]) * t);
                l += partLeft[q][i] * e;
                r += partRight[q][i] * e;
            }
        }
    }
};

ModelNote modelNote (int key, double midiVelocity, double a4 = 440.0)
{
    const auto& pm = PianoModel::instance();
    ModelNote m;
    int d = 0;
    const int a = pm.nearestAnchor (key, d);
    const double tr = std::pow (2.0, d / 12.0);
    const auto xf = pm.crossfade (a, (float) midiVelocity);
    m.parts = xf.count;
    // the sound starts at the crossfade's pivot p, (1 - t) o_0 + t o_1 between the parts' onsets (one part: its
    // onset); a transposed key: both parts resampled about p, a part's strings start at p + (o - p) / r, and a part
    // that started before p plays from there (advanced)
    double onset[2] {};
    for (int q = 0; q < xf.count; ++q)
        onset[q] = (double) pm.onsetAt (a, pm.layerBlend (xf.velocity[q]));
    const double pivot = xf.count == 2 ? (1.0 - xf.position) * onset[0] + xf.position * onset[1] : onset[0];
    m.onsetSeconds = std::ceil (pivot * kFs - 1.0e-9) / kFs;
    for (int q = 0; q < xf.count; ++q)
        m.partOnset[q] = std::max (m.onsetSeconds, std::ceil ((pivot + (onset[q] - pivot) / tr) * kFs - 1.0e-9) / kFs);
    for (int i = 0; i < pm.modeCount (a); ++i)
    {
        const double f = (double) pm.ratio (a, i) * (double) pm.f1 (a) * tr * a4 / 440.0;
        if (! (f < 0.49 * kFs))
            continue;
        m.freq.push_back (f);
        m.decay.push_back ((double) pm.decay (a, i) * tr);
        std::complex<double> l = 0.0, r = 0.0;
        for (int q = 0; q < xf.count; ++q)
        {
            const auto b = pm.layerBlend (xf.velocity[q]);
            const float wq = xf.weight[q][PianoModel::crossfadeBand ((double) pm.ratio (a, i) * (double) pm.f1 (a))];
            const auto pl = pm.amplitudeAt (a, i, b, 0) * wq, pr = pm.amplitudeAt (a, i, b, 1) * wq;
            // transposed about the pivot p: x exp(lambda (1 - r) p) on the anchor's pole
            const auto rot = std::exp (std::complex<double> (-(double) pm.decay (a, i), 2.0 * M_PI * (double) pm.ratio (a, i) * (double) pm.f1 (a))
                                       * ((1.0 - tr) * pivot));
            m.partLeft[q].push_back (std::complex<double> (pl.real(), pl.imag()) * rot);
            m.partRight[q].push_back (std::complex<double> (pr.real(), pr.imag()) * rot);
            l += m.partLeft[q].back();
            r += m.partRight[q].back();
        }
        m.left.push_back (l);
        m.right.push_back (r);
        m.partial.push_back (pm.partial (a, i));
    }
    return m;
}

/** Energy-weighted centre of a partial's unison components (within 3 % of its strongest). */
double modelPartialCentre (const ModelNote& m, int partial)
{
    auto energyOf = [&] (size_t i) { return 0.5 * (std::norm (m.left[i]) + std::norm (m.right[i])) / (2.0 * std::max (m.decay[i], 1.0e-3)); };
    int dom = -1;
    for (size_t i = 0; i < m.freq.size(); ++i)
        if (m.partial[i] == partial && (dom < 0 || energyOf (i) > energyOf ((size_t) dom)))
            dom = (int) i;
    if (dom < 0)
        return 0.0;
    double num = 0.0, den = 0.0;
    for (size_t i = 0; i < m.freq.size(); ++i)
        if (m.partial[i] == partial && std::abs (m.freq[i] / m.freq[(size_t) dom] - 1.0) < 0.03)
        {
            num += energyOf (i) * m.freq[i];
            den += energyOf (i);
        }
    return num / den;
}

void testPitchAndInharmonicity()
{
    std::printf ("Piano pitch and inharmonicity\n");
    PianoVoice v;
    v.prepare (kFs, 7);
    StrikeSettings s;
    s.unisonCents = 0.0f; // the unison components meet at their partial's centre: one clean peak
    s.crackLevel = 0.0f;
    s.absorption = 0.0f;

    auto renderKey = [&] (int key, float vel, double seconds) {
        v.prepare (kFs, 7);
        v.strike (key, vel, s);
        std::vector<float> out ((size_t) (seconds * kFs));
        WindState calm;
        VoiceWindSettings ws;
        for (size_t pos = 0; pos < out.size(); pos += 32)
        {
            v.controlTick (calm, ws, 0.0f, 32.0f / (float) kFs);
            v.render (out.data() + pos, (int) std::min<size_t> (32, out.size() - pos));
        }
        return out;
    };

    // Piano I plays the recorded tuning (x a4 / 440): A4 sits where the Salamander's A4 did, within
    // 1 cent of the model's partial-1 centre and within 25 cents of equal temperament.
    const auto a4 = renderKey (69, 0.6f, 1.5);
    const size_t n = 1 << 16;
    auto mag = magnitudeSpectrum (a4, 2000, n);
    const double f1 = peakHz (mag, kFs, n, 400.0, 480.0);
    const double modelF1 = modelPartialCentre (modelNote (69, 0.6 * 127.0), 1);
    std::printf ("  A4 fundamental %.2f Hz (model %.2f Hz, %+.2f cents; %+.1f cents from 440)\n", f1, modelF1,
                 1200.0 * std::log2 (f1 / modelF1), 1200.0 * std::log2 (f1 / 440.0));
    CHECK (std::abs (1200.0 * std::log2 (f1 / modelF1)) < 1.0, "A4 = %f, model %f", f1, modelF1);
    CHECK (std::abs (1200.0 * std::log2 (f1 / 440.0)) < 25.0, "A4 = %f", f1);

    // C2: Piano I's partials sit where the recorded Yamaha C5's did - stretched by the stiff
    // string, irregularities and all (the model's ratio f_12 / f_1).
    const int key = 36;
    const auto c2 = renderKey (key, 0.8f, 2.0);
    mag = magnitudeSpectrum (c2, 1000, n);
    const double f1c = peakHz (mag, kFs, n, 60.0, 70.0);
    const auto note = modelNote (key, 0.8 * 127.0);
    const double predicted = f1c * modelPartialCentre (note, 12) / modelPartialCentre (note, 1);
    const double measured = peakHz (mag, kFs, n, predicted * 0.99, predicted * 1.01);
    std::printf ("  C2: partial 12 at %.2f Hz (harmonic %.2f, model ratio predicts %.2f)\n", measured, 12.0 * f1c, predicted);
    CHECK (std::abs (measured - predicted) < 0.6, "partial 12 %f vs %f", measured, predicted);
    CHECK (measured - 12.0 * f1c > 1.0, "partials are stretched");
}

void testVelocityIsDistance()
{
    std::printf ("Thunder: velocity -> distance -> absorbed transient\n");
    auto attackCentroid = [] (int velocity) {
        PetrichorEngine e;
        e.prepare (kFs, 512);
        EngineParams p = dryParams();
        p.crackLevel = 1.0f;
        p.airAbsorption = 0.4f;
        p.stormDistanceM = 1500.0f;
        e.setParams (p);
        std::vector<float> l, r;
        render (e, 0.2, l, r, [&] (size_t pos) { if (pos == 0) e.noteOn (60, velocity); });
        const auto m = mono (l, r);
        const size_t n = 2048; // ~43 ms of attack
        return centroidHz (magnitudeSpectrum (m, 0, n), kFs, n);
    };

    const double close = attackCentroid (127), mid = attackCentroid (80), far = attackCentroid (30);
    std::printf ("  attack centroid V=127 %.0f Hz, V=80 %.0f Hz, V=30 %.0f Hz\n", close, mid, far);
    CHECK (close > mid && mid > far, "brightness must fall with distance");
    CHECK (close > 2.0 * far, "close crack vs distant thud: %f / %f", close, far);
}

/** Air absorption on Piano I's three classes (B13): the strings (S), the body bank (G) and the strike modes (K) each
    carry e^{-alpha(f) x} per mode, so a note struck from a distance (velocity is distance) has, class by class,
    exactly the spectrum of the near note with every frequency weighted by atmos::absorptionGain. The classes are
    isolated by difference (the model is linear): G = (S + G) - S, K = (S + K) - S. */
void testAbsorptionOnClasses()
{
    std::printf ("Atmospheric absorption: per-mode gain on the strings, the body and the strike modes\n");
    constexpr size_t kLen = (size_t) 1 << 15; // 0.68 s from the strike
    const float kDistance = 8000.0f;
    auto renderClasses = [&] (int key, int vel, float absorption, bool body, bool strike) {
        PetrichorEngine e;
        e.prepare (kFs, 512);
        EngineParams p = dryParams();
        p.airAbsorption = absorption;
        p.stormDistanceM = kDistance;
        e.setParams (p);
        e.setModelClasses (body, strike);
        std::vector<float> l, r;
        render (e, 0.75, l, r, [&] (size_t pos) { if (pos == 0) e.noteOn (key, vel); });
        return mono (l, r);
    };
    auto minus = [] (std::vector<float> a, const std::vector<float>& b) {
        for (size_t i = 0; i < a.size(); ++i) a[i] -= b[i];
        return a;
    };
    for (int key : { 36, 60, 84 })
    {
        const int vel = 70;
        const float x = atmos::velocityToDistance ((float) vel, kDistance); // the engine's own distance, absorption 1
        struct Case { const char* name; std::vector<float> near, far; };
        const auto nearS = renderClasses (key, vel, 0.0f, false, false), farS = renderClasses (key, vel, 1.0f, false, false);
        const auto nearG = minus (renderClasses (key, vel, 0.0f, true, false), nearS);
        const auto farG = minus (renderClasses (key, vel, 1.0f, true, false), farS);
        const auto nearK = minus (renderClasses (key, vel, 0.0f, false, true), nearS);
        const auto farK = minus (renderClasses (key, vel, 1.0f, false, true), farS);
        const Case cases[3] = { { "strings", nearS, farS }, { "body", nearG, farG }, { "strike", nearK, farK } };
        for (const auto& c : cases)
        {
            const auto A = magnitudeSpectrum (c.near, 0, kLen), B = magnitudeSpectrum (c.far, 0, kLen);
            double near = 0.0, far = 0.0, predicted = 0.0;
            for (size_t k = 1; k < A.size(); ++k)
            {
                const double f = (double) k * kFs / (double) kLen, g = atmos::absorptionGain ((float) f, x);
                near += A[k] * A[k];
                far += B[k] * B[k];
                predicted += A[k] * A[k] * g * g;
            }
            const double measuredDb = 10.0 * std::log10 (far / near), predictedDb = 10.0 * std::log10 (predicted / near);
            std::printf ("  key %d V%d, %.0f m, %s: absorbed power %.2f dB, predicted %.2f dB\n", key, vel, x, c.name,
                         measuredDb, predictedDb);
            CHECK (near > 0.0 && predictedDb < -0.3, "key %d %s: the near note sounds and the distance matters", key, c.name);
            CHECK (std::abs (measuredDb - predictedDb) < 0.3, "key %d %s: per-mode absorption (%.2f dB against %.2f dB)", key,
                   c.name, measuredDb, predictedDb);
        }
    }
}

/** The worst |level difference| (dB) between two renders in 300 ms frames where the reference is within
    40 dB of its loudest frame (the fused storm's level check). */
double worstFrameDb (const std::vector<float>& reference, const std::vector<float>& variant)
{
    constexpr size_t kFrame = 14400; // 300 ms at 48 kHz
    const size_t frames = std::min (reference.size(), variant.size()) / kFrame;
    double loudest = 0.0;
    for (size_t f = 0; f < frames; ++f)
        loudest = std::max (loudest, energy (reference, f * kFrame, (f + 1) * kFrame));
    double worst = 0.0;
    for (size_t f = 0; f < frames; ++f)
    {
        const double a = energy (reference, f * kFrame, (f + 1) * kFrame), b = energy (variant, f * kFrame, (f + 1) * kFrame);
        if (a < 1.0e-4 * loudest)
            continue;
        worst = std::max (worst, std::abs (10.0 * std::log10 (std::max (b, 1.0e-30) / a)));
    }
    return worst;
}

void testThunderIsOnlyTheStrike()
{
    std::printf ("Thunder: the strike, and below C4 a rumble that only modulates (pitch sag)\n");
    CHECK (PianoVoice::thunderKeyWeight (60) == 0.0f && PianoVoice::thunderKeyWeight (72) == 0.0f, "nothing from middle C up");
    CHECK (PianoVoice::thunderKeyWeight (21) == 1.0f && PianoVoice::thunderKeyWeight (33) > PianoVoice::thunderKeyWeight (48),
           "the weight grows toward A0");
    CHECK (PianoVoice::rumbleDepth (60, 1.0f, 1.0f) == 0.0f && PianoVoice::rumbleDepth (33, 0.0f, 0.5f) == 0.0f,
           "rumble depth 0 from middle C up and at mix 0");
    CHECK (std::abs (PianoVoice::rumbleDepth (33, 1.0f, 0.5f) - 2.0f * PianoVoice::rumbleDepth (33, 0.5f, 0.5f)) < 1.0e-6f
           && PianoVoice::rumbleDepth (21, 1.0f, 1.0f) <= 1.0f, "rumble depth linear in the mix, at most 1");

    const int keys[5] = { 21, 33, 45, 60, 72 };

    // With the wind off the ratio is the hammer's own tiny upward glide (never below 1, <= 0.0011) unless
    // the rumble runs: below middle C it sags the pitch by at most kRumbleSagCents x D x 1.2 during its
    // swells and hands it back exactly once they end; from middle C up the rumble controls change nothing.
    for (int key : keys)
    {
        auto trace = [key] (float rumble, float seconds, float& end) {
            PianoVoice v;
            v.prepare (kFs, 9);
            StrikeSettings s;
            s.rumbleLevel = rumble;
            s.rumbleSeconds = seconds;
            v.strike (key, 100.0f / 127.0f, s);
            end = v.isRumbling() ? v.getRumbleSeconds() : 0.0f;
            WindState calm;
            VoiceWindSettings ws;
            std::vector<float> ratios, out (32);
            for (int block = 0; block < (int) (3.0 * kFs / 32); ++block)
            {
                v.controlTick (calm, ws, 0.0f, 32.0f / (float) kFs);
                v.render (out.data(), 32);
                ratios.push_back (v.getPitchRatio());
            }
            return ratios;
        };
        float endOff = 0.0f, endOn = 0.0f, endShort = 0.0f;
        const auto off = trace (0.0f, 3.5f, endOff), on = trace (1.0f, 3.5f, endOn), brief = trace (1.0f, 0.6f, endShort);
        float lowest = 2.0f, highest = 0.0f;
        for (float r : off) { lowest = std::min (lowest, r); highest = std::max (highest, r); }
        CHECK (endOff == 0.0f && lowest >= 1.0f && highest <= 1.0011f, "key %d: no sag without the rumble (%f..%f)", key, lowest, highest);
        const float depth = PianoVoice::rumbleDepth (key, 1.0f, 27.0f / 126.0f);
        if (key >= 60)
        {
            CHECK (off == on && off == brief && endOn == 0.0f, "key %d: pitch independent of the rumble controls", key);
            continue;
        }
        double sag = 0.0;
        for (size_t t = 0; t < on.size(); ++t) sag = std::min (sag, 1200.0 * std::log2 ((double) on[t] / off[t]));
        CHECK (sag < -0.05 && sag >= -1.2 * PianoVoice::kRumbleSagCents * depth - 0.01,
               "key %d: the rumble sags the pitch %.2f cents (depth %.3f)", key, sag, depth);
        bool back = endShort > 0.0f && endShort < 2.5f;
        for (size_t t = (size_t) ((endShort + 0.05f) * kFs / 32.0f); back && t < brief.size(); ++t) back &= brief[t] == off[t];
        CHECK (back, "key %d: after its swells (%.2f s) the pitch is the plain note's again", key, endShort);
        std::printf ("  key %d V100, mix 1: depth %.3f, deepest sag %.2f cents\n", key, depth, sag);
    }
}

void testThunderRumbleModulates()
{
    std::printf ("Thunder: the rumble modulates the note below C4 - character, not level, and no sound of its own\n");

    // Default parameters with the weather off, the rumble controls as given.
    auto renderNote = [] (int key, int vel, float mix, float decay, double seconds, float character = 0.0f,
                          float* peak = nullptr) {
        PetrichorEngine e;
        e.prepare (kFs, 512);
        EngineParams p;
        p.windSpeedMs = 0.0f;
        p.windAir = 0.0f;
        p.rainLevel = 0.0f;
        p.rainRateMMh = 0.0f;
        p.rumbleMix = mix;
        p.rumbleDecayS = decay;
        p.character = character;
        e.setParams (p);
        std::vector<float> l, r;
        render (e, seconds, l, r, [&] (size_t pos) { if (pos == 0) e.noteOn (key, vel); });
        if (peak != nullptr)
        {
            *peak = 0.0f;
            for (size_t i = 0; i < l.size(); ++i)
                *peak = std::isfinite (l[i]) && std::isfinite (r[i]) ? std::max ({ *peak, std::abs (l[i]), std::abs (r[i]) })
                                                                     : INFINITY;
        }
        return mono (l, r);
    };
    auto db = [] (double ratio) { return 10.0 * std::log10 (std::max (ratio, 1.0e-30)); };

    // 1: level: every third key below middle C at V 40/80/120 holds its 300 ms level within 1 dB at the
    // default mix, within 2 dB at mix 1 with the longest roll.
    double worstHalf = 0.0, worstFull = 0.0;
    int worstKey = 0;
    for (int key = 21; key < 60; key += 3)
        for (int vel : { 40, 80, 120 })
        {
            const auto off = renderNote (key, vel, 0.0f, 3.5f, 8.0);
            const double half = worstFrameDb (off, renderNote (key, vel, 0.5f, 3.5f, 8.0));
            const double full = worstFrameDb (off, renderNote (key, vel, 1.0f, 12.0f, 8.0));
            CHECK (half <= 1.0 && full <= 2.0, "key %d V%d: level moves %.2f dB (mix 0.5), %.2f dB (mix 1, decay 12)", key, vel, half, full);
            if (half > worstHalf) { worstHalf = half; worstKey = key; }
            worstFull = std::max (worstFull, full);
        }
    std::printf ("  keys 21-57 (every third), V 40/80/120: level within %.2f dB at mix 0.5 (worst key %d), %.2f dB at mix 1\n",
                 worstHalf, worstKey, worstFull);

    // 2: it adds no sound: below the note's own first partial (0.75 f1) the spectrum does not grow, and the
    // tone darkens over the first swells: the partials above 8 f1 fall against those up to 3 f1.
    constexpr size_t kFft = (size_t) 1 << 15;
    for (int key : { 28, 33 })
    {
        const auto off = renderNote (key, 80, 0.0f, 3.5f, 3.0), on = renderNote (key, 80, 0.5f, 3.5f, 3.0);
        const double f1 = 440.0 * std::pow (2.0, (key - 69) / 12.0);
        double lowOff = 0.0, lowOn = 0.0, loOff = 0.0, loOn = 0.0, hiOff = 0.0, hiOn = 0.0;
        for (size_t s0 = (size_t) (0.1 * kFs); s0 + kFft <= (size_t) (1.2 * kFs); s0 += kFft / 4)
        {
            const auto A = magnitudeSpectrum (off, s0, kFft), B = magnitudeSpectrum (on, s0, kFft);
            for (size_t k = 1; k < A.size(); ++k)
            {
                const double f = (double) k * kFs / (double) kFft, a = A[k] * A[k], b = B[k] * B[k];
                if (f >= 5.0 && f < 0.75 * f1) { lowOff += a; lowOn += b; }
                if (f >= 0.75 * f1 && f < 3.25 * f1) { loOff += a; loOn += b; }
                if (f >= 8.5 * f1 && f < 24.0 * f1) { hiOff += a; hiOn += b; }
            }
        }
        const double below = db (lowOn / lowOff), darker = db (hiOn / hiOff) - db (loOn / loOff);
        CHECK (below < 0.5, "key %d V80: nothing added below the note (%+.2f dB under 0.75 f1)", key, below);
        CHECK (darker < -0.5 && darker > -6.0, "key %d V80: the upper partials darken %.2f dB against the lower", key, darker);
        std::printf ("  key %d V80, mix 0.5, 0.1-1.2 s: under 0.75 f1 %+.2f dB; partials > 8 f1 against <= 3 f1 %+.2f dB\n",
                     key, below, darker);
    }

    // 3: from middle C up nothing moves, whatever the rumble controls say (also on Piano II).
    const int highKeys[3] = { 60, 72, 96 };
    for (int key : highKeys)
        for (float character : { 0.0f, 1.0f })
        {
            if (character > 0.0f && key != 60) continue;
            const auto ref = renderNote (key, 100, 0.0f, 3.5f, 3.0, character);
            double peak = 0.0, diff = 0.0;
            for (float x : ref) peak = std::max (peak, (double) std::abs (x));
            const float settings[4][2] = { { 0.5f, 3.5f }, { 1.0f, 3.5f }, { 1.0f, 12.0f }, { 0.5f, 0.5f } };
            for (const auto& st : settings)
            {
                const auto other = renderNote (key, 100, st[0], st[1], 3.0, character);
                for (size_t i = 0; i < ref.size(); ++i) diff += std::abs ((double) ref[i] - other[i]);
            }
            CHECK (peak > 0.01 && diff == 0.0, "key %d (character %g): rumble controls change nothing (peak %f, diff %g)",
                   key, character, peak, diff);
        }

    // Piano II is modulated below C4 too, at the same level.
    {
        const auto off = renderNote (33, 80, 0.0f, 3.5f, 4.0, 1.0f), on = renderNote (33, 80, 0.5f, 3.5f, 4.0, 1.0f);
        double moved = 0.0;
        for (size_t i = 0; i < off.size(); ++i) moved += std::abs ((double) on[i] - off[i]);
        const double level = worstFrameDb (off, on);
        CHECK (moved > 0.0 && level <= 1.0, "Piano II key 33: modulated (%g), level within %.2f dB", moved, level);
    }

    // 4: 20 s of the most extreme rumble on A0 stays finite and inside the master's range.
    for (int vel : { 127, 1 })
    {
        float peak = 0.0f;
        renderNote (21, vel, 1.0f, 12.0f, 20.0, 0.0f, &peak);
        CHECK (std::isfinite (peak) && peak <= 1.0f, "A0 V%d, mix 1, decay 12, 20 s: peak %f", vel, peak);
    }
}

void testPianoIIsSynthesised()
{
    std::printf ("Piano I: synthesised from the Salamander Grand model (Yamaha C5), no recorded audio\n");
    const auto& pm = PianoModel::instance();
    CHECK (pm.isValid() && pm.numAnchors() > 0, "model loaded (%d anchors)", pm.numAnchors());

    auto renderVoice = [] (int key, int velocity, StrikeSettings s, double seconds, std::vector<float>& l,
                           std::vector<float>& r, int* jitter = nullptr, bool* fromModel = nullptr) {
        PianoVoice v;
        v.prepare (kFs, 5);
        v.strike (key, (float) velocity / 127.0f, s);
        if (jitter != nullptr)
        {
            *jitter = 0;
            while (*jitter < v.getForceLength() && v.getForce()[*jitter] <= 0.0f)
                ++*jitter;
        }
        if (fromModel != nullptr)
            *fromModel = v.usesModel();
        l.assign ((size_t) (seconds * kFs), 0.0f);
        r.assign (l.size(), 0.0f);
        WindState calm;
        VoiceWindSettings ws;
        for (size_t pos = 0; pos < l.size(); pos += 32)
        {
            const int n = (int) std::min<size_t> (32, l.size() - pos);
            v.controlTick (calm, ws, 0.0f, 32.0f / (float) kFs);
            v.render (l.data() + pos, r.data() + pos, n);
        }
    };

    StrikeSettings s;
    s.crackLevel = 0.0f;
    s.absorption = 0.0f;
    s.multipath = 0.0f;
    s.rumbleLevel = 0.0f;

    // The voice is the model: L and R against a double-precision synthesis of the same modes
    // (sum Re(A e^(lambda t)) from the onset, x the global gain), at three keys and velocities.
    const double gain = std::pow (10.0, PianoVoice::modelGainDb() / 20.0);
    const int cases[3][2] = { { 60, 80 }, { 33, 124 }, { 72, 40 } };
    std::vector<float> l, r;
    for (const auto& c : cases)
    {
        const int key = c[0], velocity = c[1];
        int jitter = 0;
        bool fromModel = false;
        renderVoice (key, velocity, s, 2.0, l, r, &jitter, &fromModel);
        const auto m = modelNote (key, std::round ((double) velocity / 127.0 * 127.0 * 1000.0) / 1000.0);
        double err = 0.0, sig = 0.0;
        for (size_t t = 0; t < l.size(); ++t)
        {
            std::complex<double> yl = 0.0, yr = 0.0;
            if (t >= (size_t) jitter)
                m.synth (m.onsetSeconds + (double) (t - (size_t) jitter) / kFs, yl, yr);
            const double rl = gain * yl.real(), rr = gain * yr.real();
            err += (l[t] - rl) * (l[t] - rl) + (r[t] - rr) * (r[t] - rr);
            sig += rl * rl + rr * rr;
        }
        const double nullDb = 10.0 * std::log10 (err / std::max (sig, 1.0e-30));
        std::printf ("  key %d V=%d: %zu modes, voice vs model %.1f dB\n", key, velocity, m.freq.size(), nullDb);
        CHECK (fromModel && nullDb < -40.0, "key %d V=%d: the voice reproduces the model (%f dB)", key, velocity, nullDb);
    }

    // The spectrum follows the model: partials 2 and 3 against partial 1, against the same analysis
    // of the model's own synthesis.
    int jitter60 = 0;
    renderVoice (60, 80, s, 4.0, l, r, &jitter60);
    const auto out = mono (l, r);
    const auto m60 = modelNote (60, 80.0);
    const size_t n = 16384, start = (size_t) (0.05 * kFs);
    std::vector<float> reference (start + n, 0.0f);
    for (size_t t = start; t < start + n; ++t)
    {
        const double time = m60.onsetSeconds + (double) (t - (size_t) jitter60) / kFs;
        std::complex<double> y = 0.0;
        for (size_t i = 0; i < m60.freq.size(); ++i)
            y += 0.5 * (m60.left[i] + m60.right[i]) * std::exp (std::complex<double> (-m60.decay[i], 2.0 * M_PI * m60.freq[i]) * time);
        reference[t] = (float) (gain * y.real());
    }
    const auto mag = magnitudeSpectrum (out, start, n);
    const auto magRef = magnitudeSpectrum (reference, start, n);
    const double f1 = peakHz (mag, kFs, n, 250.0, 275.0);
    auto level = [&] (const std::vector<double>& spectrum, int p) {
        const double hz = modelPartialCentre (m60, p);
        const size_t bin = (size_t) std::lround (hz * n / kFs);
        double peak = 0.0;
        for (size_t i = bin - 3; i <= bin + 3; ++i) peak = std::max (peak, spectrum[i]);
        return 20.0 * std::log10 (peak);
    };
    for (int p : { 2, 3 })
    {
        const double got = level (mag, p) - level (mag, 1), want = level (magRef, p) - level (magRef, 1);
        std::printf ("  C4 V=80: partial %d at %+.1f dB re partial 1 (model %+.1f dB)\n", p, got, want);
        CHECK (std::abs (got - want) < 0.5, "partial %d level %f vs %f", p, got, want);
    }

    // The double decay of a real string: the prompt sound falls away, the aftersound sings on.
    auto fundamentalDb = [&] (double at) {
        const size_t w = 8192;
        const auto spec = magnitudeSpectrum (out, (size_t) (at * kFs), w);
        double peak = 0.0;
        const size_t bin = (size_t) std::lround (f1 * w / kFs);
        for (size_t i = bin - 2; i <= bin + 2; ++i) peak = std::max (peak, spec[i]);
        return 20.0 * std::log10 (peak);
    };
    const double early = (fundamentalDb (0.1) - fundamentalDb (0.9)) / 0.8;
    const double late = (fundamentalDb (2.5) - fundamentalDb (3.7)) / 1.2;
    std::printf ("  C4 fundamental decays %.1f dB/s at first, %.1f dB/s later\n", early, late);
    CHECK (early > 1.8 * late && late > 0.0, "prompt sound, then aftersound");

    // Stereo as recorded: L and R differ; stereo width 0 folds them to mono exactly.
    {
        double diff = 0.0, sum = 0.0;
        for (size_t t = 0; t < l.size(); ++t) { diff += std::abs ((double) l[t] - r[t]); sum += std::abs ((double) l[t]) + std::abs ((double) r[t]); }
        std::printf ("  stereo: |L - R| / (|L| + |R|) = %.3f at width 0.7\n", diff / sum);
        CHECK (diff > 0.02 * sum, "Piano I is stereo");
        StrikeSettings mono0 = s;
        mono0.stereoWidth = 0.0f;
        std::vector<float> l0, r0;
        renderVoice (60, 80, mono0, 0.5, l0, r0);
        CHECK (l0 == r0, "stereo width 0: mono");
    }

    // Hammer hardness re-voices the recorded strike (the difference force through d = A / F_meas):
    // harder is brighter, the una corda darker; default hardness is the recording.
    auto brightness = [&] (float hardness, bool soft) {
        StrikeSettings h = s;
        h.hammerHardness = hardness;
        h.softPedal = soft;
        std::vector<float> hl, hr;
        renderVoice (60, 90, h, 0.6, hl, hr);
        const auto spec = magnitudeSpectrum (mono (hl, hr), 0, 16384);
        return centroidHz (spec, kFs, 16384);
    };
    const double dull = brightness (0.2f, false), recorded = brightness (0.5f, false), bright = brightness (0.9f, false);
    const double unaCorda = brightness (0.5f, true);
    std::printf ("  C4 V=90 centroid: hardness 0.2 %.0f Hz, 0.5 %.0f Hz, 0.9 %.0f Hz; una corda %.0f Hz\n", dull, recorded, bright, unaCorda);
    CHECK (dull < recorded && recorded < bright, "hardness re-voices the strike");
    CHECK (unaCorda < recorded, "una corda is darker");

    // Louder is louder: the model's velocity layers.
    auto rms = [&] (int velocity) {
        std::vector<float> vl, vr;
        renderVoice (60, velocity, s, 0.5, vl, vr);
        return 10.0 * std::log10 (energy (mono (vl, vr), 0, vl.size()) / (double) vl.size());
    };
    const double pp = rms (30), mf = rms (80), ff = rms (124);
    std::printf ("  C4 level: V=30 %.1f dB, V=80 %.1f dB, V=124 %.1f dB\n", pp, mf, ff);
    CHECK (pp < mf - 3.0 && mf < ff - 3.0, "velocity layers");
}

//==============================================================================
// Piano I's body (PianoBody): class G (the global bank) and class K (the strike modes).

/** A strike of anchor a at a MIDI velocity, as PianoVoice hands it to the body: the recorded hammer, one contact,
    the velocity's crossfade (B20), the key transposed by `semitones`. */
BodyStrike bodyStrikeFor (int a, float velocity, int delaySamples = 0, int semitones = 0)
{
    const auto& pm = PianoModel::instance();
    BodyStrike s;
    s.valid = true;
    s.anchor = a;
    s.velocity = velocity;
    const auto xf = pm.crossfade (a, velocity);
    s.parts = xf.count;
    for (int q = 0; q < xf.count; ++q)
    {
        s.partVelocity[q] = xf.velocity[q];
        for (int k = 0; k < PianoModel::kCrossfadeBands; ++k)
            s.partWeight[q][k] = xf.weight[q][k];
        s.partOnset[q] = (double) pm.onsetAt (a, pm.layerBlend (xf.velocity[q]));
    }
    // the sound's first instant: the crossfade's pivot between the parts' onsets
    s.onsetSeconds = xf.count == 2 ? (1.0 - xf.position) * s.partOnset[0] + xf.position * s.partOnset[1] : s.partOnset[0];
    s.onsetSample = std::ceil (s.onsetSeconds * kFs - 1.0e-9);
    s.delaySamples = delaySamples;
    s.transpose = std::pow (2.0, semitones / 12.0);
    s.gain = 1.0f;
    s.thetaCur = s.thetaMeas = 1.0e-4f;
    s.order = 2.5f;
    s.taps = 1;
    s.tapGain[0] = 1.0f;
    s.tapCoef[0] = 1.0f;
    return s;
}

/** Renders a standalone body: strikes at sample 0, control ticks every 32 samples (as the engine does). */
void renderBody (PianoBody& body, const std::vector<BodyStrike>& strikes, size_t length, std::vector<float>& l,
                 std::vector<float>& r, const std::function<void (size_t)>& each = {})
{
    for (const auto& s : strikes)
        body.strike (s);
    l.assign (length, 0.0f);
    r.assign (length, 0.0f);
    for (size_t pos = 0; pos < length; pos += 32)
    {
        body.controlTick();
        body.render (l.data() + pos, r.data() + pos, (int) std::min<size_t> (32, length - pos));
        if (each)
            each (pos);
    }
}

/** Double-precision synthesis of one strike's classes G and K by the reference renderer's rule: model time
    T = (onsetSample + n - delay) / fs at output sample n; per part of the crossfade (x its weight) G is
    sum Re(A e^(lambda T)) from the part's first sample (not before the strike's: an earlier part is advanced);
    strike mode i is Re(A e^(lambda (T - t_i))) from ceil(t_i fs) (not before the strike's first sample either),
    t_i = onset_part - pre + delay_i (transposed:
    frequency and decay x r, start p + (t_i - p) / r about the pivot p = onsetSeconds, but for the class G
    companions). */
void bodyReference (const BodyStrike& s, size_t length, bool global, bool strike, std::vector<double>& l, std::vector<double>& r)
{
    const auto& pm = PianoModel::instance();
    l.assign (length, 0.0);
    r.assign (length, 0.0);
    const int a = s.anchor;
    auto add = [&] (std::complex<double> al, std::complex<double> ar, double sigma, double f, long first, double t0) {
        const std::complex<double> lambda (-sigma, 2.0 * M_PI * f);
        first = std::max (first, 0L);
        const double t = (s.onsetSample + (double) first - (double) s.delaySamples) / kFs - t0;
        const std::complex<double> z = std::exp (lambda / kFs);
        std::complex<double> x = std::exp (lambda * t) * (double) s.gain;
        for (size_t n = (size_t) first; n < length; ++n, x *= z)
        {
            l[n] += (al * x).real();
            r[n] += (ar * x).real();
        }
    };
    for (int q = 0; q < s.parts; ++q)
    {
        // the part's weight in a mode's crossfade band (its frequency in the anchor's frame)
        auto weightAt = [&] (double hz) { return (double) s.partWeight[q][PianoModel::crossfadeBand (hz)]; };
        const double partSample = std::ceil (s.partOnset[q] * kFs - 1.0e-9);
        if (global)
        {
            const auto blend = pm.bodyBlend (s.partVelocity[q]);
            std::vector<float> gains ((size_t) std::max (1, pm.bodyBands()));
            pm.bodyGainsDb (a, blend, gains.data());
            for (int p = 0; p < pm.bodyPoles(); ++p)
            {
                if (pm.bodyKind (p) == PianoModel::kBodyNoiseFloor || ! ((double) pm.bodyFreq (p) < 0.49 * kFs))
                    continue;
                std::complex<double> amp[2];
                const double weight = weightAt ((double) pm.bodyFreq (p));
                for (int ch = 0; ch < 2; ++ch)
                {
                    float lm = 0, ph = 0;
                    if (pm.bodyLogAmplitude (a, p, ch, blend, gains.data(), lm, ph))
                        amp[ch] = std::polar (std::exp ((double) lm) * weight, (double) ph);
                }
                add (amp[0], amp[1], pm.bodyDecay (p), pm.bodyFreq (p),
                     (long) std::max (partSample - s.onsetSample, 0.0) + s.delaySamples, 0.0);
            }
        }
        if (strike)
        {
            const auto blend = pm.strikeBlend (s.partVelocity[q]);
            for (int i = 0; i < pm.strikeModeCount (a); ++i)
            {
                const double tr = pm.strikeFollowsBody (a, i) ? 1.0 : s.transpose;
                const double f = (double) pm.strikeFreq (a, i) * tr;
                if (! (f < 0.49 * kFs))
                    continue;
                const auto al = pm.strikeAmplitudeAt (a, i, blend, 0), ar = pm.strikeAmplitudeAt (a, i, blend, 1);
                const double weight = weightAt ((double) pm.strikeFreq (a, i));
                const double ti = s.onsetSeconds + (s.partOnset[q] + pm.strikeDelaySteps (a, i) * pm.strikeStep() - pm.strikePre()
                                                    - s.onsetSeconds) / tr;
                const double ki = std::ceil (ti * kFs - 1.0e-9);
                add (std::complex<double> (al.real(), al.imag()) * weight, std::complex<double> (ar.real(), ar.imag()) * weight,
                     pm.strikeDecay (a, i) * tr, f, (long) std::max (ki - s.onsetSample, 0.0) + s.delaySamples, ti);
            }
        }
    }
}

void testPianoBody()
{
    std::printf ("Piano I body: the global bank (G) and the strike modes (K)\n");
    const auto& pm = PianoModel::instance();
    CHECK (pm.bodyPoles() > 0 && pm.maxStrikeModes() > 0, "the model holds a body (%d poles) and strike modes (%d at most)",
           pm.bodyPoles(), pm.maxStrikeModes());
    if (pm.bodyPoles() == 0 || pm.maxStrikeModes() == 0)
        return;

    // Velocity: the body's stored layers and the strike modes' layers blend between their centres; below the
    // first, its values x v / v_first down to layer 1's centre, then the SFZ's velocity gain re that centre (B19).
    for (int i = 0; i < pm.bodyStoredLayers(); ++i)
    {
        const float c = (float) pm.layerCentre (pm.bodyStoredLayer (i) - 1);
        const auto b = pm.bodyBlend (c);
        CHECK (b.count == 1 && b.index[0] == i && b.scale == 1.0f, "body blend at stored layer %d", pm.bodyStoredLayer (i));
        if (i + 1 < pm.bodyStoredLayers())
        {
            const auto m = pm.bodyBlend (0.5f * (c + (float) pm.layerCentre (pm.bodyStoredLayer (i + 1) - 1)));
            CHECK (m.count == 2 && m.index[0] == i && std::abs (m.weight[1] - 0.5f) < 1e-6f, "body blend half way after layer %d", i);
        }
    }
    {
        const float first = (float) pm.layerCentre (pm.bodyStoredLayer (0) - 1);
        const auto b = pm.bodyBlend (0.5f * first);
        CHECK (b.count == 1 && b.index[0] == 0 && std::abs (b.scale - 0.5f) < 1e-6f, "body below its first layer: scale %f", b.scale);
        const float firstK = (float) pm.layerCentre (pm.strikeStoredLayer (0) - 1);
        const auto k = pm.strikeBlend (0.5f * firstK);
        auto sfz = [] (double v) { return 1.0 + 0.73 * ((v / 127.0) * (v / 127.0) - 1.0); };
        const double wantK = sfz (0.5 * firstK) / sfz (firstK);
        CHECK (k.count == 1 && k.index[0] == 0 && std::abs (k.weight[0] - wantK) < 1e-6, "strike modes below their first layer (%f, SFZ %f)",
               k.weight[0], wantK);
        const auto top = pm.strikeBlend (127.0f);
        CHECK (top.count == 1 && top.index[0] == pm.strikeStoredLayers() - 1 && top.weight[0] == 1.0f, "strike modes above the last");
    }

    // Exactness: the float bank and pool against a double-precision synthesis of the same poles (G + K),
    // at layer centres and between them (B20: the two layers' crossfade), with the strings' first sample late by
    // a jitter, and on transposed keys (the strike modes but the class G companions follow the strings).
    int d = 0;
    const int cases[6][3] = { { 21, 50, 0 }, { 60, 60, 17 }, { 75, 124, 5 }, { 105, 92, 31 }, { 104, 124, 9 }, { 32, 64, 3 } };
    std::vector<float> l, r;
    std::vector<double> rl, rr;
    for (const auto& c : cases)
    {
        const int a = pm.nearestAnchor (c[0], d);
        const auto s = bodyStrikeFor (a, (float) c[1], c[2], d);
        PianoBody body;
        body.prepare (kFs);
        body.setStereoWidth (0.7f);
        const size_t length = (size_t) (1.0 * kFs);
        renderBody (body, { s }, length, l, r);
        bodyReference (s, length, true, true, rl, rr);
        double err = 0.0, sig = 0.0, early = 0.0;
        for (size_t t = 0; t < length; ++t)
        {
            err += (l[t] - rl[t]) * (l[t] - rl[t]) + (r[t] - rr[t]) * (r[t] - rr[t]);
            sig += rl[t] * rl[t] + rr[t] * rr[t];
            if (t < (size_t) c[2])
                early += (double) l[t] * l[t] + (double) r[t] * r[t];
        }
        const double nullDb = 10.0 * std::log10 (err / std::max (sig, 1.0e-30));
        std::printf ("  key %d (anchor %d %+d) V=%d (%d part%s, strings from sample %d): %d poles, %d strike modes, body vs synthesis %.1f dB\n",
                     c[0], pm.anchorKey (a), d, c[1], s.parts, s.parts == 1 ? "" : "s", c[2], body.getGlobalPoles(),
                     pm.strikeModeCount (a), nullDb);
        CHECK (nullDb < -60.0 && sig > 0.0, "key %d V=%d: the body is the model (%f dB)", c[0], c[1], nullDb);
        CHECK (early == 0.0, "key %d: nothing before the strings' first sample", c[0]);
    }

    // The strike's controls on the body: re-contacts are delayed, scaled copies; hammer revoicing and
    // distance act per pole; stereo width 0 folds the body to mono.
    const int a60 = pm.nearestAnchor (60, d);
    const size_t len = (size_t) (0.8 * kFs);
    auto run = [&] (const BodyStrike& s, std::vector<float>& ol, std::vector<float>& orr, float width = 0.7f) {
        PianoBody body;
        body.prepare (kFs);
        body.setStereoWidth (width);
        renderBody (body, { s }, len, ol, orr);
    };
    std::vector<float> l1, r1, l2, r2;
    const auto base = bodyStrikeFor (a60, 80.0f);
    run (base, l1, r1);
    {
        auto two = base;
        two.taps = 2;
        two.tapDelay[1] = 173;
        two.tapGain[1] = 0.5f;
        two.tapCoef[1] = 1.0f;
        run (two, l2, r2);
        double err = 0.0, sig = 0.0;
        for (size_t t = 0; t < len; ++t)
        {
            const double el = l1[t] + (t >= 173 ? 0.5 * l1[t - 173] : 0.0), er = r1[t] + (t >= 173 ? 0.5 * r1[t - 173] : 0.0);
            err += (l2[t] - el) * (l2[t] - el) + (r2[t] - er) * (r2[t] - er);
            sig += el * el + er * er;
        }
        const double nullDb = 10.0 * std::log10 (err / sig);
        std::printf ("  a re-contact at 173 samples, gain 0.5: %.1f dB from the delayed copy\n", nullDb);
        CHECK (nullDb < -70.0, "a re-contact adds a delayed, scaled copy (%f dB)", nullDb);
    }
    auto bandEnergy = [&] (const std::vector<float>& x, double lo, double hi) {
        const size_t n = 16384;
        const auto m = magnitudeSpectrum (x, 0, n);
        double e = 0.0;
        for (size_t i = (size_t) (lo * n / kFs); i < std::min (m.size(), (size_t) (hi * n / kFs)); ++i)
            e += m[i] * m[i];
        return e;
    };
    {
        auto louder = base;
        louder.impulseRatio = 2.0f;
        run (louder, l2, r2);
        const double ratioDb = 10.0 * std::log10 (energy (l2, 0, len) / energy (l1, 0, len));
        CHECK (std::abs (ratioDb - 6.0206) < 0.01, "twice the hammer's impulse is +6 dB (%f)", ratioDb);

        auto harder = base;
        harder.thetaCur = 0.5f * base.thetaMeas;
        run (harder, l2, r2);
        const double c1 = centroidHz (magnitudeSpectrum (l1, 0, 16384), kFs, 16384), c2 = centroidHz (magnitudeSpectrum (l2, 0, 16384), kFs, 16384);
        std::printf ("  centroid: recorded hammer %.0f Hz, a harder one %.0f Hz\n", c1, c2);
        CHECK (c2 > c1, "a harder hammer brightens the body");

        auto far = base;
        far.absorbingDistance = 300.0f;
        run (far, l2, r2);
        const double lowDrop = bandEnergy (l2, 50.0, 500.0) / bandEnergy (l1, 50.0, 500.0);
        const double highDrop = bandEnergy (l2, 4000.0, 12000.0) / bandEnergy (l1, 4000.0, 12000.0);
        std::printf ("  300 m of air: below 500 Hz %.2f dB, 4-12 kHz %.1f dB\n", 10.0 * std::log10 (lowDrop), 10.0 * std::log10 (highDrop));
        CHECK (lowDrop > 0.85 && highDrop < 0.5 * lowDrop, "distance darkens the body");

        auto zero = base;
        zero.gain = 0.0f;
        run (zero, l2, r2);
        CHECK (energy (l2, 0, len) == 0.0 && energy (r2, 0, len) == 0.0, "no gain (character II): no body");

        run (base, l2, r2, 0.0f);
        CHECK (l2 == r2 && energy (l2, 0, len) > 0.0, "stereo width 0: mono");
    }

    // Classes switch independently; a cleared body is idle; it falls idle on its own once silent.
    {
        PianoBody body;
        body.prepare (kFs);
        body.setClasses (true, false);
        renderBody (body, { base }, 4800, l2, r2);
        CHECK (body.getActiveStrikeModes() == 0 && body.getActiveGlobalPoles() > 0, "G alone");
        body.clear();
        CHECK (body.isIdle(), "clear() silences the body");
        body.setClasses (false, true);
        renderBody (body, { base }, 4800, l2, r2);
        CHECK (body.getActiveStrikeModes() > 0 && body.getActiveGlobalPoles() == 0, "K alone");

        body.clear();
        body.setClasses (true, true);
        int poles1s = -1, idleAt = -1;
        renderBody (body, { base }, (size_t) (90.0 * kFs), l2, r2, [&] (size_t pos) {
            if (pos == (size_t) kFs) poles1s = body.getActiveGlobalPoles();
            if (idleAt < 0 && body.isIdle()) idleAt = (int) pos;
        });
        std::printf ("  C4 V=80: %d of %d bank poles active after 1 s, idle after %.1f s\n", poles1s, body.getGlobalPoles(), idleAt / kFs);
        CHECK (poles1s < body.getGlobalPoles() && idleAt > 0, "the bank trims itself and falls idle");
    }

    // A full pool recycles its quietest slots: never more than kPoolSlots, always finite.
    {
        PianoBody body;
        body.prepare (kFs);
        int most = 0;
        bool finite = true;
        std::vector<BodyStrike> strikes;
        for (int k = 0; k < pm.numAnchors(); ++k)
        {
            auto s = bodyStrikeFor (k, 124.0f, k % 40);
            s.taps = 3;
            for (int t = 1; t < 3; ++t)
            {
                s.tapDelay[t] = 40 * t + k;
                s.tapGain[t] = 0.4f / (float) t;
                s.tapCoef[t] = 0.5f;
            }
            strikes.push_back (s);
        }
        renderBody (body, strikes, (size_t) (0.5 * kFs), l2, r2, [&] (size_t pos) {
            most = std::max (most, body.getActiveStrikeModes());
            for (size_t t = pos; t < std::min (pos + 32, l2.size()); ++t)
                finite &= std::isfinite (l2[t]) && std::isfinite (r2[t]);
        });
        std::printf ("  %d strikes x 3 contacts at once: pool peak %d of %d slots\n", pm.numAnchors(), most, PianoBody::kPoolSlots);
        CHECK (most <= PianoBody::kPoolSlots && most > 0 && finite, "the pool recycles (peak %d)", most);
    }

    // In the engine: Piano I plays the body (it is in the output), Piano II never strikes it, all-sound-off clears it.
    auto engineRender = [&] (float character, bool body, int key, int velocity, double seconds, std::vector<float>& ol,
                             std::vector<float>& orr, PetrichorEngine* keep = nullptr) {
        PetrichorEngine local;
        PetrichorEngine& e = keep != nullptr ? *keep : local;
        e.prepare (kFs, 512);
        EngineParams p = dryParams();
        p.character = character;
        p.resonance = 0.0f;
        e.setParams (p);
        e.setModelClasses (body, body);
        render (e, seconds, ol, orr, [&] (size_t pos) { if (pos == 0) e.noteOn (key, velocity); });
    };
    {
        engineRender (0.0f, true, 60, 80, 1.0, l1, r1);
        engineRender (0.0f, false, 60, 80, 1.0, l2, r2);
        const double on = energy (l1, 0, l1.size()), off = energy (l2, 0, l2.size());
        std::vector<float> diff (l1.size());
        for (size_t t = 0; t < diff.size(); ++t) diff[t] = l1[t] - l2[t];
        const double bodyDb = 10.0 * std::log10 (energy (diff, 0, diff.size()) / off);
        std::printf ("  engine C4 V=80: the body is %.1f dB against the strings over 1 s\n", bodyDb);
        CHECK (on != off && bodyDb > -30.0 && bodyDb < 0.0, "Piano I's body is in the output (%f dB)", bodyDb);

        // C6: below its fundamental (1047 Hz) the 79-800 Hz band at 0.64 s is the body's.
        auto lowBand = [&] (bool body) {
            std::vector<float> bl, br;
            engineRender (0.0f, body, 84, 60, 1.0, bl, br);
            const size_t n = 8192, at = (size_t) (0.64 * kFs) - n / 2;
            const auto m = magnitudeSpectrum (mono (bl, br), at, n);
            double e = 0.0;
            for (size_t i = (size_t) (79.0 * n / kFs); i <= (size_t) (800.0 * n / kFs); ++i)
                e += m[i] * m[i];
            return e;
        };
        const double withBody = lowBand (true), strings = lowBand (false);
        std::printf ("  engine C6 V=60, 79-800 Hz at 0.64 s: %+.1f dB with the body\n", 10.0 * std::log10 (withBody / strings));
        CHECK (withBody > 2.0 * strings, "the body fills C6's low bands");

        engineRender (1.0f, true, 48, 100, 0.5, l1, r1);
        engineRender (1.0f, false, 48, 100, 0.5, l2, r2);
        CHECK (l1 == l2 && r1 == r2 && energy (l1, 0, l1.size()) > 0.0, "Piano II: the body changes nothing");

        PetrichorEngine e;
        engineRender (0.0f, true, 60, 100, 0.3, l1, r1, &e);
        CHECK (! e.getBody().isIdle(), "Piano I strikes the body");
        e.allSoundOff();
        CHECK (e.getBody().isIdle(), "all sound off clears the body");
        PetrichorEngine e2;
        engineRender (1.0f, true, 60, 100, 0.3, l1, r1, &e2);
        CHECK (e2.getBody().isIdle(), "Piano II leaves the body idle");
    }
}

/** Velocity continuity (plans B12, B19, B20): Piano I plays between its sixteen recorded layers by crossfading the
    two neighbouring layers (B20, PianoModel::crossfade), so level and timbre must move smoothly with the MIDI
    velocity, and the sound at a layer's own velocity must be that layer's model. Rendered as the player hears it:
    no weather, no sympathetic strings, the default (recorded) unison. The limits are relative to what the
    recordings themselves force: per key, a step between two layer centres may move the level by its centres'
    difference spread over the velocities between them (+ 0.5 dB), never less than 1.0 dB, and each third-octave band
    likewise (never less than 1.5 dB); the level may fall only where the centres themselves fall (the recordings do:
    C4 0.15 / 0.40 dB at layers 14-16). Below layer 1 the level follows the Salamander SFZ's velocity gain
    (amp_veltrack 73 %) re layer 1's centre. Keys: B12's three, A1 and A7 (B19's soft-layer blow-ups) and G#7 (B20: a
    transposed anchor). */
void testPianoVelocityContinuity()
{
    std::printf ("Piano I: velocity continuity across the recorded layers\n");
    const auto& pm = PianoModel::instance();
    CHECK (pm.isValid(), "model loaded");
    if (! pm.isValid())
        return;

    // Third-octave band powers (dB) and the total level (dB) of the first 0.5 s of the engine's two channels.
    constexpr size_t kLen = 24000, kFft = 32768;
    struct Analysis { double levelDb = -200.0; std::vector<double> bandDb; };
    auto analyse = [&] (int key, int velocity) {
        PetrichorEngine e;
        e.prepare (kFs, 512);
        EngineParams p = dryParams();
        p.character = 0.0f;
        p.resonance = 0.0f;
        p.unisonCents = EngineParams{}.unisonCents;   // the default (recorded) unison and stereo width: the sound
        p.stereoWidth = EngineParams{}.stereoWidth;   // the player hears
        e.setParams (p);
        std::vector<float> l, r;
        render (e, 0.5, l, r, [&] (size_t pos) { if (pos == 0) e.noteOn (key, velocity); });
        Analysis a;
        double en = 0.0;
        for (size_t t = 0; t < kLen; ++t) en += (double) l[t] * l[t] + (double) r[t] * r[t];
        a.levelDb = 10.0 * std::log10 (en + 1.0e-30);
        std::vector<double> power (kFft / 2, 0.0);
        for (const auto* ch : { &l, &r })
        {
            std::vector<std::complex<double>> x (kFft);
            for (size_t t = 0; t < kLen; ++t)
                x[t] = (double) (*ch)[t] * (0.5 - 0.5 * std::cos (2.0 * M_PI * ((double) t + 0.5) / (double) kLen));
            fft (x);
            for (size_t k = 0; k < kFft / 2; ++k) power[k] += std::norm (x[k]);
        }
        for (int b = 0;; ++b)
        {
            const double lo = 31.25 * std::pow (2.0, b / 3.0), hi = 31.25 * std::pow (2.0, (b + 1) / 3.0);
            if (hi > 16500.0) break;
            double sum = 0.0;
            for (size_t k = (size_t) std::ceil (lo * (double) kFft / kFs); k < (size_t) std::ceil (hi * (double) kFft / kFs) && k < power.size(); ++k)
                sum += power[k];
            a.bandDb.push_back (10.0 * std::log10 (sum + 1.0e-30));
        }
        return a;
    };
    // The Salamander SFZ's velocity gain (linear amplitude), amp_veltrack 73 %: 1 + 0.73 ((v / 127)^2 - 1).
    auto sfzDb = [] (double v) { return 20.0 * std::log10 (1.0 + 0.73 * ((v / 127.0) * (v / 127.0) - 1.0)); };

    int centre[PianoModel::kLayers];
    for (int l = 0; l < PianoModel::kLayers; ++l)
        centre[l] = pm.layerCentre (l);
    // the segment of velocity v (the step v - 1 -> v): -1 below layer 1, kLayers - 1 above the last, else L with
    // centre[L] < v <= centre[L + 1]
    auto segmentOf = [&] (int v) {
        if (v <= centre[0]) return -1;
        for (int l = 0; l + 1 < PianoModel::kLayers; ++l)
            if (v <= centre[l + 1]) return l;
        return PianoModel::kLayers - 1;
    };

    // A1 and A7 (the soft-layer blow-ups of B19) beside B12's three, and G#7 (B20: A7 transposed down).
    const int keys[6] = { 21, 33, 60, 96, 104, 105 };
    for (int key : keys)
    {
        std::vector<Analysis> an (128);
        for (int v = 1; v <= 127; ++v)
            an[(size_t) v] = analyse (key, v);
        const size_t nb = an[1].bandDb.size();

        // forced band step per segment and band: the centres' difference over the velocity steps between them
        std::vector<std::vector<double>> forced (PianoModel::kLayers, std::vector<double> (nb, 0.0));
        for (int l = 0; l + 1 < PianoModel::kLayers; ++l)
            for (size_t i = 0; i < nb; ++i)
                forced[(size_t) l][i] = std::abs (an[(size_t) centre[l + 1]].bandDb[i] - an[(size_t) centre[l]].bandDb[i])
                                      / (double) (centre[l + 1] - centre[l]);
        // and the level's (B20)
        std::vector<double> forcedLevel (PianoModel::kLayers, 0.0);
        for (int l = 0; l + 1 < PianoModel::kLayers; ++l)
            forcedLevel[(size_t) l] = std::abs (an[(size_t) centre[l + 1]].levelDb - an[(size_t) centre[l]].levelDb)
                                    / (double) (centre[l + 1] - centre[l]);

        double worstLevel = 0.0, worstLevelExcess = -1.0e9, worstLevelForced = 0.0;
        double worstBandExcess = -1.0e9, worstBand = 0.0, worstBandForced = 0.0;
        int worstLevelV = 0, worstBandV = 0, worstBandIndex = 0, badLevels = 0, badBands = 0, badDecreases = 0, decreases = 0, printed = 0;
        std::vector<double> fall (PianoModel::kLayers + 1, 0.0);      // summed decreases per segment (index L + 1)
        for (int v = 2; v <= 127; ++v)
        {
            const auto& a = an[(size_t) v - 1];
            const auto& b = an[(size_t) v];
            const int seg = segmentOf (v);
            const double dl = b.levelDb - a.levelDb;
            {
                const double f = seg >= 0 && seg + 1 < PianoModel::kLayers ? forcedLevel[(size_t) seg] : 0.0;
                const double limit = std::max (1.0, f + 0.5);
                if (std::abs (dl) - limit > worstLevelExcess)
                {
                    worstLevelExcess = std::abs (dl) - limit;
                    worstLevel = std::abs (dl);
                    worstLevelForced = f;
                    worstLevelV = v;
                }
                if (std::abs (dl) > limit)
                {
                    ++badLevels;
                    if (printed++ < 8)
                        std::printf ("    key %d V %d -> %d: level step %.2f dB vs forced %.2f (limit %.2f)\n", key, v - 1, v,
                                     std::abs (dl), f, limit);
                }
            }

            // bands within 50 dB of the loudest band (as the recording comparison counts them)
            const double top = std::max (*std::max_element (a.bandDb.begin(), a.bandDb.end()), *std::max_element (b.bandDb.begin(), b.bandDb.end()));
            for (size_t i = 0; i < nb; ++i)
            {
                if (! (a.bandDb[i] > top - 50.0 && b.bandDb[i] > top - 50.0))
                    continue;
                const double step = std::abs (b.bandDb[i] - a.bandDb[i]);
                const double f = seg >= 0 && seg + 1 < PianoModel::kLayers ? forced[(size_t) seg][i] : 0.0;
                const double limit = std::max (1.5, f + 0.5);
                if (step - limit > worstBandExcess)
                {
                    worstBandExcess = step - limit;
                    worstBand = step;
                    worstBandForced = f;
                    worstBandV = v;
                    worstBandIndex = (int) i;
                }
                if (step > limit)
                {
                    ++badBands;
                    if (printed++ < 8)
                        std::printf ("    key %d V %d -> %d, band %.0f Hz: %.2f dB vs forced %.2f (limit %.2f)\n", key, v - 1, v,
                                     31.25 * std::pow (2.0, (double) i / 3.0), step, f, limit);
                }
            }

            // direction: a decrease only inside a segment whose centres fall, and within that fall
            if (dl < 0.0)
            {
                ++decreases;
                const bool falls = seg >= 0 && seg + 1 < PianoModel::kLayers
                                && an[(size_t) centre[seg + 1]].levelDb < an[(size_t) centre[seg]].levelDb;
                const double centreFall = falls ? an[(size_t) centre[seg]].levelDb - an[(size_t) centre[seg + 1]].levelDb : 0.0;
                fall[(size_t) seg + 1] += -dl;
                if (! falls || -dl > centreFall + 0.1 || fall[(size_t) seg + 1] > centreFall + 0.1)
                {
                    ++badDecreases;
                    if (printed++ < 8)
                        std::printf ("    key %d V %d -> %d: level falls %.3f dB (segment total %.3f) vs forced %.3f (the centres' fall)\n",
                                     key, v - 1, v, -dl, fall[(size_t) seg + 1], centreFall);
                }
            }
        }

        // below layer 1: the SFZ's gain re layer 1's centre, within 1 dB
        double worstSfz = 0.0;
        int worstSfzV = 0;
        for (int v = 1; v < centre[0]; ++v)
        {
            const double want = sfzDb (v) - sfzDb (centre[0]);
            const double got = an[(size_t) v].levelDb - an[(size_t) centre[0]].levelDb;
            if (std::abs (got - want) > worstSfz) { worstSfz = std::abs (got - want); worstSfzV = v; }
        }

        std::printf ("  key %d: worst level step %.2f dB vs forced %.2f (V %d -> %d), %d over; worst band step %.2f dB vs forced %.2f "
                     "(band %.0f Hz, V %d -> %d), %d over; %d decreases (%d outside a falling segment or beyond its fall); below layer 1 "
                     "within %.2f dB of the SFZ gain (V %d)\n",
                     key, worstLevel, worstLevelForced, worstLevelV - 1, worstLevelV, badLevels, worstBand, worstBandForced,
                     31.25 * std::pow (2.0, worstBandIndex / 3.0), worstBandV - 1, worstBandV, badBands, decreases, badDecreases,
                     worstSfz, worstSfzV);
        CHECK (badLevels == 0, "key %d: level steps within max(1.0, forced + 0.5) dB (%d over; worst %f dB vs forced %f at V %d)",
               key, badLevels, worstLevel, worstLevelForced, worstLevelV);
        CHECK (badBands == 0, "key %d: band steps within max(1.5, forced + 0.5) dB (%d over; worst %f dB vs forced %f at V %d)",
               key, badBands, worstBand, worstBandForced, worstBandV);
        CHECK (badDecreases == 0, "key %d: the level falls only where the layer centres fall, and no further (%d bad decreases)", key, badDecreases);
        CHECK (worstSfz <= 1.0, "key %d: below layer 1 the level follows the SFZ gain within 1 dB (%f dB at V %d)", key, worstSfz, worstSfzV);
    }

    // At each layer's own velocity the voice is that layer's model: the level to 0.1 dB and the waveform nulls.
    StrikeSettings s;
    s.crackLevel = 0.0f;
    s.absorption = 0.0f;
    s.multipath = 0.0f;
    s.rumbleLevel = 0.0f;
    const double gain = std::pow (10.0, PianoVoice::modelGainDb() / 20.0);
    double worstCentreDb = 0.0, worstNull = -200.0;
    for (int key : keys)
        for (int layer = 0; layer < PianoModel::kLayers; ++layer)
        {
            const int velocity = pm.layerCentre (layer);
            PianoVoice v;
            v.prepare (kFs, 5);
            v.strike (key, (float) velocity / 127.0f, s);
            int jitter = 0;
            while (jitter < v.getForceLength() && v.getForce()[jitter] <= 0.0f)
                ++jitter;
            std::vector<float> l ((size_t) kFs, 0.0f), r (l.size(), 0.0f);
            WindState calm;
            VoiceWindSettings ws;
            for (size_t pos = 0; pos < l.size(); pos += 32)
            {
                v.controlTick (calm, ws, 0.0f, 32.0f / (float) kFs);
                v.render (l.data() + pos, r.data() + pos, 32);
            }
            const auto m = modelNote (key, (double) velocity);
            double err = 0.0, sig = 0.0, got = 0.0;
            for (size_t t = 0; t < l.size(); ++t)
            {
                std::complex<double> yl = 0.0, yr = 0.0;
                if (t >= (size_t) jitter)
                    m.synth (m.onsetSeconds + (double) (t - (size_t) jitter) / kFs, yl, yr);
                const double rl = gain * yl.real(), rr = gain * yr.real();
                err += (l[t] - rl) * (l[t] - rl) + (r[t] - rr) * (r[t] - rr);
                sig += rl * rl + rr * rr;
                got += (double) l[t] * l[t] + (double) r[t] * r[t];
            }
            const double levelDiff = std::abs (10.0 * std::log10 (std::max (got, 1.0e-30) / std::max (sig, 1.0e-30)));
            const double nullDb = 10.0 * std::log10 (err / std::max (sig, 1.0e-30));
            worstCentreDb = std::max (worstCentreDb, levelDiff);
            worstNull = std::max (worstNull, nullDb);
            CHECK (levelDiff <= 0.1, "key %d layer %d (V %d): the render's level equals the layer model's (%f dB)", key, layer + 1, velocity, levelDiff);
        }
    std::printf ("  layer centres (%d keys x 16): render vs layer model, worst level difference %.3f dB, worst null %.1f dB\n",
                 (int) (sizeof (keys) / sizeof (keys[0])), worstCentreDb, worstNull);
    CHECK (worstNull < -40.0, "layer centres null against the layer model (%f dB)", worstNull);
}

void testStrouhalLfoRate()
{
    std::printf ("Wind: note-linked Strouhal LFO rate\n");
    auto crossings = [] (int key) {
        PianoVoice v;
        v.prepare (kFs, 99);
        StrikeSettings s;
        s.decayScale = 3.0f;
        v.strike (key, 0.7f, s);
        WindState w;
        w.meanSpeed = w.speed = 10.0f;
        w.intensity = 0.3f;
        VoiceWindSettings ws;
        int count = 0;
        float prev = 0.0f;
        const float dt = 32.0f / (float) kFs;
        std::vector<float> scratch (32);
        for (int t = 0; t < (int) (8.0f / dt); ++t)
        {
            v.controlTick (w, ws, 0.0f, dt);
            v.render (scratch.data(), 32);
            const float x = v.getWindLfo();
            if ((x > 0.0f) != (prev > 0.0f)) ++count;
            prev = x;
        }
        return count;
    };

    const int low = crossings (33), high = crossings (96);
    std::printf ("  zero crossings in 8 s: A1 %d, C7 %d\n", low, high);
    CHECK (high > 5 * std::max (low, 1), "treble turbulence must be faster");
}

void testRainCoupling()
{
    std::printf ("Rain: wind-coupled Marshall-Palmer granular texture\n");
    auto run = [] (float gustFactor, float windSpeed, double& grainRate, double& centroid) {
        RainTexture rain;
        rain.prepare (kFs, 5);
        RainSettings s;
        s.baseRateMMh = 10.0f;
        s.coupling = 1.0f;
        s.level = 1.0f;
        s.surface = 0.0f;
        s.overlay = 1.0f;
        s.fuse = 0.0f;
        s.follow = 0.0f;
        WindState w;
        w.meanSpeed = 10.0f;
        w.speed = windSpeed;
        w.gustFactor = gustFactor;
        const size_t n = (size_t) (3.0 * kFs);
        std::vector<float> l (n, 0.0f), r (n, 0.0f), pl (32), pr (32);
        for (size_t pos = 0; pos < n; pos += 32)
        {
            rain.controlTick (w, s, PianoFollow{}, 32.0f / (float) kFs);
            rain.beginBlock (32);
            rain.render (l.data() + pos, r.data() + pos, 32);
        }
        grainRate = rain.getGrainRate();
        const auto m = mono (l, r);
        double num = 0, den = 0;
        const size_t seg = 8192;
        for (size_t s0 = (size_t) kFs; s0 + seg <= n; s0 += seg)
        {
            const auto mag = magnitudeSpectrum (m, s0, seg);
            for (size_t i = 1; i < mag.size(); ++i) { num += mag[i] * mag[i] * (double) i * kFs / seg; den += mag[i] * mag[i]; }
        }
        centroid = num / den;
    };

    double lullRate, lullCentroid, gustRate, gustCentroid;
    run (0.6f, 6.0f, lullRate, lullCentroid);
    run (1.5f, 15.0f, gustRate, gustCentroid);
    std::printf ("  lull: %.0f grains/s, centroid %.0f Hz | gust: %.0f grains/s, centroid %.0f Hz\n",
                 lullRate, lullCentroid, gustRate, gustCentroid);
    CHECK (gustRate > 2.0 * lullRate, "gusts bring denser rain");
    CHECK (gustCentroid > 1.3 * lullCentroid, "gusts brighten the texture");
}


void testThunderIsTheHammer()
{
    std::printf ("Thunder: the strike lives in the hammer-string contact\n");
    auto contact = [] (int velocity, float multipath, int& peaks, float& span) {
        PianoVoice v;
        v.prepare (kFs, 11);
        StrikeSettings s;
        s.crackLevel = 0.0f;
        s.multipath = multipath;
        v.strike (48, (float) velocity / 127.0f, s);
        const float* f = v.getForce();
        const int n = v.getForceLength();
        float peak = 0.0f;
        for (int i = 0; i < n; ++i) peak = std::max (peak, f[i]);
        // Count separate contacts: rising crossings of 30 % of the main peak.
        peaks = 0;
        int first = -1, last = 0;
        for (int i = 1; i < n; ++i)
        {
            if (f[i] >= 0.3f * peak && f[i - 1] < 0.3f * peak) ++peaks;
            if (f[i] > 0.01f * peak) { if (first < 0) first = i; last = i; }
        }
        span = (float) (last - std::max (first, 0)) / (float) kFs * 1000.0f;
    };

    int hardPeaks, softPeaks, dryPeaks;
    float hardSpan, softSpan, drySpan;
    contact (127, 1.0f, hardPeaks, hardSpan);
    contact (25, 1.0f, softPeaks, softSpan);
    contact (25, 0.0f, dryPeaks, drySpan);
    std::printf ("  contacts: V=127 %d (%.1f ms) | V=25 %d (%.1f ms) | V=25 without multipath %d (%.1f ms)\n",
                 hardPeaks, hardSpan, softPeaks, softSpan, dryPeaks, drySpan);
    CHECK (hardPeaks == 1, "a close strike is one localised contact (%d)", hardPeaks);
    // The re-contacts are soft (each darker and well under the first), so they blur into one long
    // rolling contact rather than separate flams: measure the roll by its length.
    CHECK (softSpan > 2.0f * hardSpan && softSpan > 1.5f * drySpan, "a distant strike rolls through several contacts");
    CHECK (dryPeaks == 1, "multipath off: one contact");

    // No separate thunder sound: a fortissimo strike with the crack at full is heard only through the
    // string, so its spectrum lies on the string's own modes. "On" means within 0.5 % (at least 2.5 bins)
    // of a mode frequency of the voice that plays it: real stiff-string partials leave the harmonic grid
    // (A4's 13th sits at 13.66 f1), so the modes, not harmonics, are the reference. The windows must cover
    // only a small part of the spectrum, or anything would pass.
    PetrichorEngine e;
    e.prepare (kFs, 512);
    EngineParams p = dryParams();
    p.crackLevel = 1.0f;
    e.setParams (p);
    std::vector<float> l, r;
    render (e, 0.5, l, r, [&] (size_t pos) { if (pos == 0) e.noteOn (69, 127); });
    const auto m = mono (l, r);
    std::vector<double> modes;
    {
        PianoVoice v;
        v.prepare (kFs, 1);
        StrikeSettings st;
        st.a4Hz = p.tuningA4Hz;
        st.unisonCents = p.unisonCents;
        st.character = p.character;
        v.strike (69, 1.0f, st);
        for (int i = 0; i < v.getNumActiveModes(); ++i)
            if (v.getModeHz (i) > 0.0f) modes.push_back (v.getModeHz (i));
    }
    const size_t n = 8192;
    const auto mag = magnitudeSpectrum (m, 0, n);
    double onModes = 0.0, onHarmonics = 0.0, total = 0.0, covered = 0.0, bins = 0.0;
    for (size_t i = 1; i < mag.size(); ++i)
    {
        const double f = (double) i * kFs / (double) n;
        const double p2 = mag[i] * mag[i];
        total += p2;
        if (f <= 300.0)
            continue;
        bool near = false;
        for (double mf : modes) near |= std::abs (f - mf) <= std::max (0.005 * mf, 2.5 * kFs / (double) n);
        const double harmonic = f / 440.0;
        onModes += near ? p2 : 0.0;
        onHarmonics += std::abs (harmonic - std::round (harmonic)) < 0.04 * std::max (1.0, std::round (harmonic) * 0.5) ? p2 : 0.0;
        covered += near ? 1.0 : 0.0;
        bins += 1.0;
    }
    std::printf ("  crack energy on the string's %zu modes: %.1f %% (their windows cover %.1f %% of the spectrum); "
                 "on the harmonic grid: %.1f %%\n", modes.size(), 100.0 * onModes / total, 100.0 * covered / bins,
                 100.0 * onHarmonics / total);
    CHECK (onModes / total > 0.95, "the crack is heard through the string, not beside it");
    CHECK (covered / bins < 0.25, "the mode windows are narrow enough to tell (%.1f %% of the spectrum)", 100.0 * covered / bins);
}

void testWindFuse()
{
    std::printf ("Wind: overlay <-> fuse\n");
    double firstCents = 0.0;
    auto pitchSpread = [&firstCents] (float fuse) {
        PianoVoice v;
        v.prepare (kFs, 21);
        StrikeSettings s;
        s.decayScale = 3.0f;
        v.strike (60, 0.6f, s);
        WindState w;
        w.meanSpeed = 12.0f;
        w.intensity = 0.4f;
        VoiceWindSettings ws;
        ws.fuse = fuse;
        ws.pitch = 1.0f;
        KolmogorovNoise gust;
        gust.reset (5);
        const float dt = 32.0f / (float) kFs;
        std::vector<float> scratch (32);
        double sum = 0.0, sum2 = 0.0;
        int count = 0;
        for (int t = 0; t < (int) (6.0f / dt); ++t)
        {
            w.gust = gust.advance (0.4f, dt);
            w.gustFactor = std::max (0.0f, 1.0f + w.intensity * w.gust);
            w.speed = w.meanSpeed * w.gustFactor;
            v.controlTick (w, ws, 0.0f, dt);
            v.render (scratch.data(), 32);
            if (t == 0)
                firstCents = 1200.0 * std::log2 ((double) v.getPitchRatio());
            if (t * dt > 1.0f)
            {
                const double cents = 1200.0 * std::log2 ((double) v.getPitchRatio());
                sum += cents; sum2 += cents * cents; ++count;
            }
        }
        const double mean = sum / count;
        return std::sqrt (std::max (0.0, sum2 / count - mean * mean));
    };

    const double overlay = pitchSpread (0.0f), fused = pitchSpread (1.0f);
    std::printf ("  pitch deviation (rms cents): overlay %.2f, fused %.2f\n", overlay, fused);
    CHECK (overlay < 0.01, "overlay leaves the note's pitch alone");
    CHECK (fused > 3.0, "fused wind bends the note like an Aeolian tone");
    CHECK (std::abs (firstCents) < 0.05 * fused, "the bend grows in over the strike (%.3f cents at the first tick)", firstCents);

    // The timbre (band sweep and gust tilt) recolours the note at a held level: 300 ms frames within 1 dB
    // at the default depth and 2 dB at the strongest, while the spectral centroid moves.
    auto renderWind = [] (int key, float speed, float timbre, float turbulence) {
        PetrichorEngine e;
        e.prepare (kFs, 512);
        EngineParams p;
        p.rainLevel = 0.0f;
        p.rumbleMix = 0.0f;
        p.windAir = 0.0f;
        p.windBlend = 1.0f;
        p.windPitch = 0.0f;
        p.windSpeedMs = speed;
        p.windTimbre = timbre;
        p.turbulence = turbulence;
        e.setParams (p);
        std::vector<float> l, r;
        render (e, 2.0, l, r);
        l.clear(); r.clear();
        render (e, 6.0, l, r, [&] (size_t pos) { if (pos == 0) e.noteOn (key, 80); });
        return mono (l, r);
    };
    for (int key : { 33, 60, 84 })
    {
        const auto calm = renderWind (key, 0.0f, 0.4f, 0.35f);
        const auto byDefault = renderWind (key, 8.0f, 0.4f, 0.35f), strongest = renderWind (key, 30.0f, 1.0f, 1.0f);
        const double levelDefault = worstFrameDb (calm, byDefault), levelMax = worstFrameDb (calm, strongest);
        double moved = 0.0;
        for (size_t s0 = 0; s0 + 8192 <= (size_t) (3.0 * kFs); s0 += 8192)
        {
            const double a = centroidHz (magnitudeSpectrum (calm, s0, 8192), kFs, 8192);
            const double b = centroidHz (magnitudeSpectrum (strongest, s0, 8192), kFs, 8192);
            moved = std::max (moved, std::abs (b / a - 1.0));
        }
        CHECK (levelDefault <= 1.0 && levelMax <= 2.0, "key %d: wind timbre holds the level (%.2f dB default, %.2f dB max)",
               key, levelDefault, levelMax);
        CHECK (moved > 0.02, "key %d: wind timbre moves the spectral centroid (%.1f %%)", key, 100.0 * moved);
        std::printf ("  key %d V80, wind timbre: level within %.2f dB (default), %.2f dB (max); centroid moves up to %.1f %%\n",
                     key, levelDefault, levelMax, 100.0 * moved);
    }
}

void testRainOverlayAndFuse()
{
    std::printf ("Rain: overlay follows the piano, fuse lives inside it\n");

    // Overlay with full follow is silent when the piano is, and present when it plays.
    auto overlayEnergy = [] (float pianoEnvelope) {
        RainTexture rain;
        rain.prepare (kFs, 9);
        RainSettings s;
        s.baseRateMMh = 20.0f; s.level = 1.0f; s.overlay = 1.0f; s.fuse = 0.0f; s.follow = 1.0f;
        WindState w;
        PianoFollow piano { pianoEnvelope, 800.0f };
        const size_t n = (size_t) kFs;
        std::vector<float> l (n, 0.0f), r (n, 0.0f), pl (32), pr (32);
        for (size_t pos = 0; pos < n; pos += 32)
        {
            rain.controlTick (w, s, piano, 32.0f / (float) kFs);
            rain.beginBlock (32);
            rain.render (l.data() + pos, r.data() + pos, 32);
        }
        return energy (l, n / 2, n) + energy (r, n / 2, n);
    };
    const double quiet = overlayEnergy (0.0f), loud = overlayEnergy (1.0f);
    std::printf ("  overlay energy, follow=1: piano silent %.2e, piano playing %.2e\n", quiet, loud);
    CHECK (quiet < 1e-9 && loud > 1e-4, "overlay rain follows the piano");

    // Fused rain makes no sound of its own...
    auto engineRender = [] (float blend, float level, bool play) {
        PetrichorEngine e;
        e.prepare (kFs, 512);
        EngineParams p = dryParams();
        p.rainRateMMh = 25.0f;
        p.rainLevel = level;
        p.rainBlend = blend;
        p.rainFollow = 0.0f;
        p.sustain = 2.0f;
        e.setParams (p);
        std::vector<float> l, r;
        render (e, 3.0, l, r, [&] (size_t pos) { if (play && pos == 0) { e.noteOn (57, 90); e.noteOn (64, 80); } });
        return mono (l, r);
    };
    const auto silentFuse = engineRender (1.0f, 0.8f, false);
    const auto silentOverlay = engineRender (0.0f, 0.8f, false);
    std::printf ("  no notes: fused rain energy %.2e, overlay rain energy %.2e\n",
                 energy (silentFuse, 0, silentFuse.size()), energy (silentOverlay, 0, silentOverlay.size()));
    CHECK (energy (silentFuse, 0, silentFuse.size()) == 0.0, "fused rain only exists inside the piano");
    CHECK (energy (silentOverlay, 0, silentOverlay.size()) > 1e-4, "overlay rain plays on its own");

    // ...but shimmers inside the notes: each drop kicks the pitch of the partials in its band, which relaxes
    // in kRainKickSeconds. Nothing is added: no hiss above the notes, the level holds, and the kick depth is
    // zero without fuse and bounded at the extremes.
    {
        RainTexture rain;
        rain.prepare (kFs, 9);
        RainSettings rs;
        rs.baseRateMMh = 25.0f; rs.level = 0.8f; rs.overlay = 0.0f; rs.fuse = 0.0f;
        WindState w;
        PianoFollow piano;
        rain.controlTick (w, rs, piano, 32.0f / (float) kFs);
        const float none = rain.getFusedKickCents();
        rs.fuse = 1.0f;
        rain.controlTick (w, rs, piano, 32.0f / (float) kFs);
        const float some = rain.getFusedKickCents();
        rs.baseRateMMh = 150.0f; rs.level = 1.0f; rs.surface = 1.0f; rs.coupling = 1.0f;
        w.meanSpeed = w.speed = 30.0f; w.gustFactor = 1.0f;
        float most = 0.0f;
        for (int t = 0; t < 200; ++t)
        {
            rain.controlTick (w, rs, piano, 32.0f / (float) kFs);
            most = std::max (most, rain.getFusedKickCents());
        }
        CHECK (none == 0.0f && some > 0.0f && most <= 20.0f && std::isfinite (most),
               "kick depth: 0 without fuse, %.2f cents per drop fused, at most %.2f at the extremes", some, most);
    }
    {
        PianoVoice plain, wet;
        plain.prepare (kFs, 4);
        wet.prepare (kFs, 4);
        StrikeSettings st;
        plain.strike (45, 0.7f, st);
        wet.strike (45, 0.7f, st);
        WindState calm;
        VoiceWindSettings ws;
        std::vector<float> a (32), b (32);
        double ea = 0.0, eb = 0.0, kicked = 0.0, inBand = 0.0, outBand = 0.0;
        bool settled = true;
        for (int t = 0; t < (int) (2.0 * kFs / 32); ++t)
        {
            plain.controlTick (calm, ws, 2.0f, 32.0f / (float) kFs);
            wet.controlTick (calm, ws, 2.0f, 32.0f / (float) kFs);
            if (t == 100)
            {
                wet.rainDrop (1.0f, 2000.0f); // band-pass Q 0.6 at 600 Hz
                for (int i = 0; i < wet.getNumActiveModes(); ++i)
                {
                    const float c = std::abs (wet.getModeDetuneCents (i)), f = wet.getModeHz (i);
                    kicked = std::max (kicked, (double) c);
                    if (f > 400.0f && f < 900.0f) inBand = std::max (inBand, (double) c);
                    if (f > 5000.0f) outBand = std::max (outBand, (double) c);
                }
            }
            if (t > 100 + (int) (0.6 * kFs / 32))
                for (int i = 0; i < wet.getNumActiveModes(); ++i) settled &= wet.getModeDetuneCents (i) == 0.0f;
            plain.render (a.data(), 32);
            wet.render (b.data(), 32);
            for (int i = 0; i < 32; ++i) { ea += (double) a[i] * a[i]; eb += (double) b[i] * b[i]; }
        }
        std::printf ("  one drop (2 cents, 600 Hz band): in-band modes %.2f cents, above 5 kHz %.3f cents; "
                     "energy %+.4f dB against the dry voice\n", inBand, outBand, 10.0 * std::log10 (eb / ea));
        CHECK (inBand > 1.0 && inBand <= 2.0 && outBand < 0.5 * inBand, "a drop kicks the partials in its band");
        CHECK (settled, "the kick relaxes back to the plain note");
        CHECK (std::abs (10.0 * std::log10 (eb / ea)) < 0.01, "a drop adds no energy");
    }

    const auto dry = engineRender (1.0f, 0.0f, true);
    const auto fused = engineRender (1.0f, 0.8f, true);
    auto band = [] (const std::vector<float>& x, double lo, double hi) {
        const size_t seg = 8192;
        double e = 0.0;
        for (size_t s0 = (size_t) (1.5 * kFs); s0 + seg <= x.size(); s0 += seg)
        {
            const auto mag = magnitudeSpectrum (x, s0, seg);
            for (size_t i = 1; i < mag.size(); ++i)
            {
                const double f = (double) i * kFs / seg;
                if (f >= lo && f < hi) e += mag[i] * mag[i];
            }
        }
        return e;
    };
    const double dryHigh = band (dry, 3000.0, 12000.0), fusedHigh = band (fused, 3000.0, 12000.0);
    double moved = 0.0, total = 0.0;
    for (size_t i = 0; i < dry.size(); ++i) { moved += ((double) fused[i] - dry[i]) * ((double) fused[i] - dry[i]); total += (double) dry[i] * dry[i]; }
    const double level = worstFrameDb (dry, fused);
    std::printf ("  sustained notes: 3-12 kHz %+.2f dB, level within %.2f dB, the shimmer moves the waveform by %.1f dB\n",
                 10.0 * std::log10 (fusedHigh / dryHigh), level, 10.0 * std::log10 (moved / total));
    CHECK (std::abs (10.0 * std::log10 (fusedHigh / dryHigh)) < 1.0, "fused rain adds no hiss above the notes");
    CHECK (level <= 1.0, "fused rain holds the notes' level");
    CHECK (moved > 1.0e-4 * total, "fused rain moves the notes (shimmer)");

    // The extremes, fused only: finite, inside the master's range, within 2 dB of the dry notes.
    {
        auto extreme = [] (float level) {
            PetrichorEngine e;
            e.prepare (kFs, 512);
            EngineParams p = dryParams();
            p.windSpeedMs = 30.0f; p.turbulence = 1.0f; p.windBlend = 1.0f; p.windPitch = 0.0f; p.windTimbre = 0.0f;
            p.rainRateMMh = 150.0f; p.rainCoupling = 1.0f; p.rainLevel = level; p.rainSurface = 1.0f; p.rainBlend = 1.0f;
            p.sustain = 2.0f;
            e.setParams (p);
            std::vector<float> l, r;
            render (e, 6.0, l, r, [&] (size_t pos) { if (pos == 0) { e.noteOn (33, 127); e.noteOn (57, 90); e.noteOn (81, 60); } });
            float peak = 0.0f;
            for (size_t i = 0; i < l.size(); ++i)
                peak = std::isfinite (l[i]) && std::isfinite (r[i]) ? std::max ({ peak, std::abs (l[i]), std::abs (r[i]) }) : INFINITY;
            return std::make_pair (mono (l, r), peak);
        };
        const auto off = extreme (0.0f), on = extreme (1.0f);
        const double level = worstFrameDb (off.first, on.first);
        CHECK (std::isfinite (on.second) && on.second <= 1.0f && level <= 2.0,
               "extreme fused rain: peak %f, level within %.2f dB", on.second, level);
    }
}

//==============================================================================
// S1: the storm follows the playing (storm_follow; atmos::playingWeight/playingActivityTarget/stormFollowWind/Rain).

/** Plays a list of events at their exact samples (velocity 0 = note-off) and renders in chunks between them. */
struct FollowPlayer
{
    struct Event { size_t at; int key, velocity; };
    PetrichorEngine& e;
    std::vector<Event> events;
    size_t pos = 0, next = 0;
    std::vector<float> left, right;   // everything rendered so far (when capture is on)
    bool capture = false;

    FollowPlayer (PetrichorEngine& engine, std::vector<Event> list, bool keep = false)
        : e (engine), events (std::move (list)), capture (keep)
    {
        std::stable_sort (events.begin(), events.end(), [] (const Event& a, const Event& b) { return a.at < b.at; });
    }

    /** Renders up to sample `end` (exclusive); the events at `end` are applied by the next call. */
    void to (size_t end)
    {
        std::vector<float> l (512), r (512);
        while (pos < end)
        {
            for (; next < events.size() && events[next].at <= pos; ++next)
            {
                if (events[next].velocity > 0) e.noteOn (events[next].key, events[next].velocity);
                else e.noteOff (events[next].key);
            }
            size_t stop = std::min (end, pos + 512);
            if (next < events.size()) stop = std::min (stop, events[next].at);
            const int n = (int) (stop - pos);
            e.process (l.data(), r.data(), n);
            if (capture)
            {
                left.insert (left.end(), l.begin(), l.begin() + n);
                right.insert (right.end(), r.begin(), r.begin() + n);
            }
            pos = stop;
        }
    }
    void seconds (double t) { to ((size_t) std::llround (t * e.getSampleRate())); }
};

/** n notes per second at a velocity for `seconds`, from t = 0, cycling over keys lo..hi; each note-off after `hold` s
    (0 = never released). */
std::vector<FollowPlayer::Event> followRun (double rate, int velocity, double seconds, int lo = 48, int hi = 72,
                                            double hold = 0.25, double fs = kFs)
{
    std::vector<FollowPlayer::Event> ev;
    const int count = (int) std::llround (rate * seconds);
    for (int k = 0; k < count; ++k)
    {
        const size_t at = (size_t) std::llround ((double) k / rate * fs);
        const int key = lo + k % (hi - lo + 1);
        ev.push_back ({ at, key, velocity });
        if (hold > 0.0)
            ev.push_back ({ at + (size_t) std::llround (hold * fs), key, 0 });
    }
    return ev;
}

EngineParams followParams (float follow)
{
    EngineParams p;
    p.windSpeedMs = 8.0f;
    p.turbulence = 0.0f;
    p.rainRateMMh = 8.0f;
    p.rainCoupling = 0.0f;
    p.stormFollow = follow;
    return p;
}

void testStormFollow()
{
    std::printf ("Storm follows the playing (storm_follow)\n");

    // The law's functions: identity at follow 0 or activity 0, the caps at the parameters' maxima.
    CHECK (atmos::stormFollowWind (8.0f, 0.0f, 1.0f) == 8.0f && atmos::stormFollowWind (8.0f, 1.0f, 0.0f) == 8.0f
               && atmos::stormFollowRain (8.0f, 0.0f, 1.0f) == 8.0f && atmos::stormFollowRain (0.0f, 1.0f, 1.0f) == 0.0f
               && atmos::stormFollowWind (0.0f, 1.0f, 1.0f) == 0.0f,
           "follow 0, activity 0 or a calm knob leave the weather exactly as set");
    CHECK (std::abs (atmos::stormFollowWind (8.0f, 1.0f, 1.0f) - 16.0f) < 1.0e-5f
               && std::abs (atmos::stormFollowRain (8.0f, 1.0f, 1.0f) - 80.0f) < 1.0e-4f
               && atmos::stormFollowWind (25.0f, 1.0f, 1.0f) == 30.0f && atmos::stormFollowRain (100.0f, 1.0f, 1.0f) == 150.0f
               && atmos::stormFollowWind (30.0f, 1.0f, 1.0f) == 30.0f && atmos::stormFollowRain (150.0f, 1.0f, 1.0f) == 150.0f,
           "full follow doubles the wind and multiplies the rain by 10, capped at 30 m/s and 150 mm/h");

    // 1-3. The activity against the float64 simulation of the law (law.py; notes on tick boundaries at 48 kHz).
    struct Mark { double t, a; };
    struct Case { const char* name; std::vector<FollowPlayer::Event> events; std::vector<Mark> marks; };
    std::vector<FollowPlayer::Event> chord;
    for (int key : { 60, 64, 67, 72 }) chord.push_back ({ 0, key, 90 });
    const std::vector<Case> cases {
        { "single V40", { { 0, 60, 40 } }, { { 0.7, 0.0213 }, { 8.0, 0.0028 } } },
        { "4/s V80 for 6 s", followRun (4.0, 80, 6.0), { { 1.0, 0.2564 }, { 2.0, 0.4062 }, { 6.0, 0.5094 }, { 10.0, 0.2001 }, { 15.0, 0.0388 } } },
        { "12/s V110 for 4 s", followRun (12.0, 110, 4.0), { { 1.0, 0.7053 }, { 2.0, 0.9227 }, { 4.0, 0.9763 }, { 8.0, 0.5123 }, { 12.0, 0.1432 }, { 15.0, 0.0529 } } },
        { "4-note chord V90, held", chord, { { 0.78, 0.3305 }, { 1.0, 0.3284 }, { 5.0, 0.1234 }, { 10.0, 0.0238 } } },
    };
    float singlePeak = 0.0f;
    for (const auto& c : cases)
    {
        PetrichorEngine e;
        e.prepare (kFs, 512);
        EngineParams p = followParams (1.0f);
        p.rainLevel = 0.0f;   // any weather: the law reads the note-ons only
        e.setParams (p);
        FollowPlayer play (e, c.events);
        double worst = 0.0;
        std::string line;
        const bool decay = std::string (c.name).rfind ("12/s", 0) == 0;
        float atStop = 0.0f, after4 = 0.0f, previous = 0.0f;
        bool monotone = true;
        // 3. While silent (from the stop at 4 s) the activity only falls.
        auto silentTo = [&] (double t)
        {
            const size_t stop = (size_t) (4.0 * kFs), end = (size_t) std::llround (t * kFs);
            while (play.pos < end)
            {
                play.to (std::min (end, play.pos + 32));
                if (play.pos == stop) atStop = previous = e.getPlayingActivity();
                if (play.pos > stop)
                {
                    monotone &= e.getPlayingActivity() <= previous;
                    previous = e.getPlayingActivity();
                }
            }
        };
        for (const auto& m : c.marks)
        {
            if (decay)
            {
                silentTo (m.t);
                if (m.t == 8.0) after4 = e.getPlayingActivity();
            }
            else if (std::string (c.name).rfind ("single", 0) == 0)
            {
                while (play.pos < (size_t) std::llround (m.t * kFs))
                {
                    play.to (play.pos + 32);
                    singlePeak = std::max (singlePeak, e.getPlayingActivity());
                }
            }
            play.seconds (m.t);
            const double a = e.getPlayingActivity();
            worst = std::max (worst, std::abs (a - m.a));
            char buf[64];
            std::snprintf (buf, sizeof buf, " %.2fs %.4f (%.4f)", m.t, a, m.a);
            line += buf;
        }
        std::printf ("  %s, A at:%s\n", c.name, line.c_str());
        CHECK (worst <= 0.005, "%s: the activity follows the law (worst %.4f)", c.name, worst);
        if (decay)
        {
            silentTo (19.0);
            const float after15 = e.getPlayingActivity();
            std::printf ("  decay: A %.4f at the stop, %.4f 4 s later, %.4f 15 s later\n", atStop, after4, after15);
            CHECK (after4 < 0.6f * atStop && after15 < 0.03f && monotone,
                   "the storm calms when the playing stops (%.4f -> %.4f -> %.4f, monotone %d)", atStop, after4, after15, (int) monotone);
        }
    }

    // 2. Velocity and rate.
    auto activityAfter = [] (double rate, int velocity, double seconds) {
        PetrichorEngine e;
        e.prepare (kFs, 512);
        EngineParams p = followParams (1.0f);
        p.rainLevel = 0.0f;
        e.setParams (p);
        FollowPlayer play (e, followRun (rate, velocity, seconds));
        play.seconds (seconds);
        return e.getPlayingActivity();
    };
    const float v80 = activityAfter (4.0, 80, 4.0), v110 = activityAfter (4.0, 110, 4.0), fast = activityAfter (8.0, 80, 4.0);
    std::printf ("  after 4 s: 4/s V80 %.3f, 4/s V110 %.3f, 8/s V80 %.3f; one V40 note peaks at %.4f\n", v80, v110, fast, singlePeak);
    CHECK (v110 >= v80 + 0.15f, "harder playing raises the storm more (%.3f vs %.3f)", v110, v80);
    CHECK (fast >= v80 + 0.2f, "faster playing raises the storm more (%.3f vs %.3f)", fast, v80);
    CHECK (singlePeak > 0.0f && singlePeak < 0.03f, "one soft note barely moves it (%.4f)", singlePeak);
    {
        PetrichorEngine e;
        e.prepare (kFs, 512);
        e.setParams (followParams (1.0f));
        FollowPlayer play (e, { { 0, 60, 0 }, { 4800, 64, 0 } });
        play.seconds (1.0);
        CHECK (e.getPlayingActivity() == 0.0f, "a velocity-0 note-on is a note-off and deposits nothing");
    }

    // 4. Only prepare() calms the storm at once: CC120 (fadeSoundOff), allSoundOff and reset keep it.
    {
        auto fresh = [] (std::vector<float>& l, std::vector<float>& r, float& wind) {
            PetrichorEngine e;
            e.prepare (kFs, 512);
            e.setParams (followParams (1.0f));
            render (e, 1.0, l, r);
            wind = e.getTelemetry().windSpeed;
        };
        std::vector<float> fl, fr, ml, mr;
        float freshWind = 0.0f;
        fresh (fl, fr, freshWind);
        PetrichorEngine e;
        e.prepare (kFs, 512);
        e.setParams (followParams (1.0f));
        FollowPlayer play (e, followRun (12.0, 110, 2.0, 48, 72, 0.0));
        play.seconds (2.0);
        const float before = e.getPlayingActivity();
        e.prepare (kFs, 512);
        const float after = e.getPlayingActivity();
        render (e, 1.0, ml, mr);
        CHECK (before > 0.5f && after == 0.0f && ml == fl && mr == fr && e.getTelemetry().windSpeed == freshWind,
               "prepare() zeroes the activity (%.3f -> %.3f) and renders as a fresh engine", before, after);

        auto trace = [] (int action) {
            PetrichorEngine x;
            x.prepare (kFs, 512);
            x.setParams (followParams (1.0f));
            FollowPlayer play (x, followRun (12.0, 110, 2.0, 48, 72, 0.0));
            play.seconds (2.0);
            if (action == 1) x.fadeSoundOff();
            if (action == 2) x.allSoundOff();
            if (action == 3) x.reset();
            std::vector<float> a;
            for (int t = 0; t < (int) (2.0 * kFs / 32); ++t)
            {
                play.to (play.pos + 32);
                a.push_back (x.getPlayingActivity());
            }
            return a;
        };
        const auto plain = trace (0);
        CHECK (trace (1) == plain && trace (2) == plain && trace (3) == plain,
               "CC120, allSoundOff and reset() leave the activity alone (%.3f -> %.3f over 2 s)", plain.front(), plain.back());
    }

    // 5-6. The wind and rain the storm reports are the law's (turbulence 0: gust factor 1; coupling 0: R = base).
    {
        struct Seen { float wind, rain, grains, activity; EngineTelemetry t; };
        auto run = [] (float follow, float windMs, float rainMMh, bool play, float& maxWind, float& maxRain) {
            PetrichorEngine e;
            e.prepare (kFs, 512);
            EngineParams p = followParams (follow);
            p.windSpeedMs = windMs;
            p.rainRateMMh = rainMMh;
            p.rainLevel = 0.35f;
            e.setParams (p);
            FollowPlayer pl (e, play ? followRun (16.0, 127, 6.0) : std::vector<FollowPlayer::Event> {});
            maxWind = maxRain = 0.0f;
            while (pl.pos < (size_t) (6.0 * kFs))
            {
                pl.to (pl.pos + 512);
                maxWind = std::max (maxWind, e.getTelemetry().windSpeed);
                maxRain = std::max (maxRain, e.getTelemetry().rainRate);
            }
            return Seen { e.getTelemetry().windSpeed, e.getTelemetry().rainRate, e.getTelemetry().grainRate,
                          e.getPlayingActivity(), e.getTelemetry() };
        };
        float mw, mr;
        for (float follow : { 0.5f, 1.0f })
        {
            const auto s = run (follow, 8.0f, 8.0f, true, mw, mr);
            const float w = atmos::stormFollowWind (8.0f, follow, s.activity), r = atmos::stormFollowRain (8.0f, follow, s.activity);
            std::printf ("  16/s V127, follow %.1f: A %.3f, wind %.2f m/s (law %.2f), rain %.1f mm/h (law %.1f)\n",
                         follow, s.activity, s.wind, w, s.rain, r);
            CHECK (std::abs (s.wind / w - 1.0f) <= 0.01f && std::abs (s.rain / r - 1.0f) <= 0.01f,
                   "follow %.1f: the reported wind and rain are the law's", follow);
        }
        const auto quiet = run (0.0f, 8.0f, 8.0f, false, mw, mr), played = run (0.0f, 8.0f, 8.0f, true, mw, mr);
        CHECK (quiet.wind == played.wind && quiet.rain == played.rain && quiet.grains == played.grains
                   && quiet.t.windGust == played.t.windGust && quiet.t.lambda == played.t.lambda
                   && quiet.t.meanDropMM == played.t.meanDropMM && quiet.t.impactSpeed == played.t.impactSpeed,
               "follow 0: the playing leaves the weather exactly as without notes");

        const auto capped = run (1.0f, 25.0f, 100.0f, true, mw, mr);
        std::printf ("  caps (wind 25, rain 100, follow 1): wind max %.3f, %.3f at 6 s; rain max %.2f, %.2f at 6 s\n",
                     mw, capped.wind, mr, capped.rain);
        CHECK (mw <= 30.0f && capped.wind >= 29.5f && mr <= 150.0f && capped.rain >= 148.0f,
               "the raised wind and rain stop at the parameters' maxima");
    }

    // 7. With the weather off the storm has nothing to raise: bit-identical at any follow (Piano I and II).
    for (float character : { 0.0f, 1.0f })
    {
        Rng rng (77);
        std::vector<FollowPlayer::Event> phrase;
        for (int k = 0; k < 40; ++k)
        {
            const size_t at = (size_t) (k * 0.2 * kFs) + (size_t) (rng.uniform() * 300.0f);
            const int key = 21 + (int) (rng.uniform() * 88.0f), velocity = 30 + (int) (rng.uniform() * 97.99f);
            phrase.push_back ({ at, key, velocity });
            phrase.push_back ({ at + (size_t) (0.5 * kFs), key, 0 });
        }
        auto play = [&] (float follow) {
            PetrichorEngine e;
            e.prepare (kFs, 512);
            EngineParams p;
            p.windSpeedMs = 0.0f;
            p.rainLevel = 0.0f;
            p.character = character;
            p.stormFollow = follow;
            e.setParams (p);
            FollowPlayer pl (e, phrase, true);
            pl.seconds (8.0);
            return std::make_pair (pl.left, pl.right);
        };
        const auto off = play (0.0f), on = play (1.0f);
        CHECK (off.first == on.first && off.second == on.second, "piano %s, weather off: follow 1 renders bit for bit as follow 0",
               character > 0.5f ? "II" : "I");
    }

    // 8. The fused side follows too: more drops land on the strings, the wind that bends and tilts them blows harder.
    {
        auto fused = [] (float follow) {
            PetrichorEngine e;
            e.prepare (kFs, 512);
            EngineParams p = followParams (follow);
            p.rainBlend = 1.0f;
            p.windBlend = 1.0f;
            p.rainLevel = 0.35f;
            e.setParams (p);
            FollowPlayer pl (e, followRun (12.0, 110, 4.0));
            pl.seconds (4.0);
            return std::make_pair (e.getTelemetry().grainRate, e.getTelemetry().windSpeed);
        };
        const auto still = fused (0.0f), raised = fused (1.0f);
        std::printf ("  fused, 12/s V110 for 4 s: drops on the strings %.1f -> %.1f /s (x%.2f), wind %.2f -> %.2f m/s (x%.2f)\n",
                     still.first, raised.first, raised.first / still.first, still.second, raised.second, raised.second / still.second);
        CHECK (raised.first >= 1.8f * still.first && raised.second >= 1.8f * still.second,
               "fused rain and wind follow the playing");
    }

    // 9. K1 with dense playing: the raised fused storm still only changes character, not level.
    {
        // 10 notes/s V100 for 4 s cycling over keys 48-72 without C4 (60), each released after 0.25 s, then a fresh
        // C4 V80 held for 4 s. C4 is left out of the run because K1 is a single-strike guarantee: a re-struck sounding
        // key interferes with its own ring, and what a 300 ms frame measures there is the phase at which the new strike
        // meets the ring (a calm piano retuned by 2 or 4 cents, with no storm at all, moves single frames by as much),
        // not a level change by the storm. The next check, "repeated notes do not swell", measures that case by
        // the whole passage's energy instead.
        std::vector<FollowPlayer::Event> dense;
        for (int k = 0; k < 40; ++k)
        {
            const size_t at = (size_t) std::llround (k * 0.1 * kFs);
            const int key = 48 + k % 24 + (k % 24 >= 12 ? 1 : 0);
            dense.push_back ({ at, key, 100 });
            dense.push_back ({ at + (size_t) (0.25 * kFs), key, 0 });
        }
        dense.push_back ({ (size_t) (4.0 * kFs), 60, 80 });
        auto play = [&dense] (const EngineParams& p) {
            PetrichorEngine e;
            e.prepare (kFs, 512);
            e.setParams (p);
            FollowPlayer pl (e, dense, true);
            pl.seconds (8.0);
            return mono (pl.left, pl.right);
        };
        EngineParams d;
        d.windBlend = 1.0f; d.rainBlend = 1.0f; d.windAir = 0.0f;
        EngineParams m = d;
        m.windSpeedMs = 15.0f; m.turbulence = 1.0f; m.windTimbre = 1.0f; m.windPitch = 0.0f;
        m.rainRateMMh = 150.0f; m.rainCoupling = 1.0f; m.rainLevel = 1.0f; m.rainSurface = 1.0f;
        EngineParams off = d;
        off.windSpeedMs = 0.0f; off.rainLevel = 0.0f;
        const auto reference = play (off);
        double level[2][2];
        for (int variant = 0; variant < 2; ++variant)
            for (int follow = 0; follow < 2; ++follow)
            {
                EngineParams p = variant == 0 ? d : m;
                p.stormFollow = follow == 0 ? 0.0f : (variant == 0 ? 0.5f : 1.0f);
                level[variant][follow] = worstFrameDb (reference, play (p));
            }
        std::printf ("  K1, 10/s V100 then a held C4: D %.2f dB (follow 0) / %.2f dB (0.5); M %.2f dB (0) / %.2f dB (1)\n",
                     level[0][0], level[0][1], level[1][0], level[1][1]);
        CHECK (level[0][0] <= 1.0 && level[1][0] <= 2.0, "K1 baseline at follow 0 (%.2f / %.2f dB)", level[0][0], level[1][0]);
        CHECK (level[0][1] <= 1.0, "K1 at the defaults with the storm following: %.2f dB", level[0][1]);
        CHECK (level[1][1] <= 2.0, "K1 at the extremes with the storm following fully: %.2f dB", level[1][1]);
    }

    // 10. Repeated notes do not swell: an 8/s V100 tremolo (0.1 s holds, 4 s, rendered 6 s) on one key with the wind
    // fused (wind blend 1, rain level 0, air 0) at follow 0 and 0.5. A re-struck key moves single 300 ms frames by
    // several dB (the phase at which the new strike meets the ring, not the storm: a calm piano retuned by 2 or 4 cents
    // does the same), so the whole passage's energy is held to 4 dB of the calm render's (wind speed 0, same follow);
    // the worst single frame is printed as information.
    {
        std::printf ("  repeated notes, 8/s V100 for 4 s, wind fused: whole-passage energy against the calm render\n");
        for (int key : { 36, 48, 60, 72, 84 })
        {
            std::vector<FollowPlayer::Event> tremolo;
            for (int k = 0; k < 32; ++k)
            {
                const size_t at = (size_t) std::llround (k * 0.125 * kFs);
                tremolo.push_back ({ at, key, 100 });
                tremolo.push_back ({ at + (size_t) (0.1 * kFs), key, 0 });
            }
            auto play = [&tremolo] (const EngineParams& p) {
                PetrichorEngine e;
                e.prepare (kFs, 512);
                e.setParams (p);
                FollowPlayer pl (e, tremolo, true);
                pl.seconds (6.0);
                return mono (pl.left, pl.right);
            };
            double level[2], frame[2];
            for (int follow = 0; follow < 2; ++follow)
            {
                EngineParams fused;
                fused.windBlend = 1.0f; fused.windAir = 0.0f; fused.rainLevel = 0.0f;
                fused.stormFollow = follow == 0 ? 0.0f : 0.5f;
                EngineParams calm = fused;
                calm.windSpeedMs = 0.0f;
                const auto reference = play (calm), storm = play (fused);
                level[follow] = 10.0 * std::log10 (std::max (energy (storm, 0, storm.size()), 1.0e-30)
                                                   / std::max (energy (reference, 0, reference.size()), 1.0e-30));
                frame[follow] = worstFrameDb (reference, storm);
                CHECK (std::abs (level[follow]) <= 4.0, "key %d, follow %.1f: the repeated notes' energy is within 4 dB of the calm render (%+.2f dB)",
                       key, follow == 0 ? 0.0 : 0.5, level[follow]);
            }
            std::printf ("    key %2d: passage %+.2f dB (follow 0) / %+.2f dB (0.5); worst 300 ms frame %.1f dB / %.1f dB (information)\n",
                         key, level[0], level[1], frame[0], frame[1]);
        }
    }
}

void testPianoCharacter()
{
    std::printf ("Piano I <-> II: softened grand to Rhodes-style tine\n");
    auto renderVoice = [] (int key, int vel, float character) {
        PianoVoice v;
        v.prepare (kFs, 3);
        StrikeSettings s;
        s.character = character;
        s.crackLevel = 0.5f;
        s.multipath = 0.0f;
        s.absorption = 0.0f;
        v.strike (key, (float) vel / 127.0f, s);
        std::vector<float> out ((size_t) (1.5 * kFs));
        WindState calm;
        VoiceWindSettings ws;
        for (size_t pos = 0; pos < out.size(); pos += 32)
        {
            v.controlTick (calm, ws, 0.0f, 32.0f / (float) kFs);
            v.render (out.data() + pos, (int) std::min<size_t> (32, out.size() - pos));
        }
        return out;
    };

    const size_t n = 1 << 15;
    const auto grand = renderVoice (60, 90, 0.0f), tine = renderVoice (60, 90, 1.0f);
    const auto gm = magnitudeSpectrum (grand, 1000, n), tm = magnitudeSpectrum (tine, 1000, n);
    const double gc = centroidHz (gm, kFs, n), tc = centroidHz (tm, kFs, n);
    std::printf ("  C4 V=90 spectral centroid: I %.0f Hz, II %.0f Hz\n", gc, tc);
    CHECK (tc < 0.7 * gc, "II is rounder than I");

    // II's partials are harmonic (a tine through a pickup); I's are stretched (stiff string).
    const double f1 = peakHz (tm, kFs, n, 250.0, 275.0);
    const double h3 = peakHz (tm, kFs, n, 3.0 * f1 * 0.99, 3.0 * f1 * 1.01);
    std::printf ("  II: f1 %.2f Hz, partial 3 at %.2f Hz (3 f1 = %.2f)\n", f1, h3, 3.0 * f1);
    CHECK (std::abs (h3 - 3.0 * f1) < 0.4, "II partials are harmonic");

    // II barks harder when played harder: more 2nd harmonic relative to the fundamental.
    auto secondHarmonic = [&] (int vel) {
        const auto x = renderVoice (60, vel, 1.0f);
        const auto m = magnitudeSpectrum (x, 500, n);
        const double a1 = m[(size_t) std::lround (f1 * n / kFs)], a2 = m[(size_t) std::lround (2.0 * f1 * n / kFs)];
        return 20.0 * std::log10 (a2 / a1);
    };
    const double soft = secondHarmonic (30), hard = secondHarmonic (127);
    std::printf ("  II 2nd harmonic: V=30 %.1f dB, V=127 %.1f dB\n", soft, hard);
    CHECK (hard > soft + 6.0, "the tine barks when struck hard");

    // Sympathetic strings (I): with the pedal down the piano keeps ringing after a staccato note.
    auto tail = [] (float resonance) {
        PetrichorEngine e;
        e.prepare (kFs, 512);
        EngineParams p = dryParams();
        p.resonance = resonance;
        e.setParams (p);
        std::vector<float> l, r;
        render (e, 2.0, l, r, [&] (size_t pos) {
            if (pos == 0) { e.setSustainPedal (true); e.noteOn (72, 100); }
        });
        const auto m = mono (l, r);
        return energy (m, (size_t) (0.5 * kFs), (size_t) (2.0 * kFs));
    };
    const double dry = tail (0.0f), ringing = tail (1.0f);
    std::printf ("  pedal-down tail energy: resonance off %.3e, on %.3e\n", dry, ringing);
    CHECK (ringing > 1.05 * dry, "free strings ring along");
}

/** Piano II's level (L1): II matches Piano I's smoothed ISO 532-1 loudness (Tools/check_loudness.py, README "Loudness
    calibration"); here the engine-side facts that stay checkable without mosqito. */
void testPianoIILevel()
{
    std::printf ("Piano II level (tineLevelDb): pinned curve, dynamics, headroom, bass spectrum\n");
    // The --calibrate meter (2 x one-pole HP at 100 Hz, RMS of 0.5 s, mono, width 0): dB.
    auto meter = [] (int key, int vel, float character) {
        PetrichorEngine e;
        e.prepare (kFs, 256);
        EngineParams p = dryParams();
        p.resonance = 0.0f;
        p.character = character;
        e.setParams (p);
        std::vector<float> l, r;
        render (e, 0.5, l, r, [&] (size_t pos) { if (pos == 0) e.noteOn (key, vel); });
        OnePoleHP h1, h2;
        h1.setCutoff (100.0f, (float) kFs);
        h2.setCutoff (100.0f, (float) kFs);
        double sum = 0.0;
        for (size_t i = 0; i < l.size(); ++i)
        {
            const float y = h2.process (h1.process (0.5f * (l[i] + r[i])));
            sum += (double) y * y;
        }
        return 10.0 * std::log10 (sum / (double) l.size() + 1e-20);
    };

    // (a) the pinned curve: the values this engine gave after L1 (the ISO 532-1 match is Tools/check_loudness.py's)
    {
        struct Pin { int key, vel; double db; };
        static const Pin pins[] = {
            { 21, 80, -29.97 },
            { 27, 80, -30.81 },
            { 33, 80, -30.88 },
            { 39, 80, -29.88 },
            { 45, 80, -29.03 },
            { 51, 80, -28.23 },
            { 57, 80, -26.75 },
            { 63, 80, -24.88 },
            { 69, 80, -28.47 },
            { 75, 80, -31.68 },
            { 81, 80, -31.12 },
            { 87, 80, -31.39 },
            { 93, 80, -36.77 },
            { 99, 80, -38.81 },
            { 105, 80, -40.08 },
            { 108, 80, -40.89 },
            { 21, 30, -39.80 },
            { 45, 30, -38.61 },
            { 60, 30, -37.90 },
            { 84, 30, -44.27 },
            { 108, 30, -51.87 },
            { 21, 127, -26.08 },
            { 45, 127, -24.03 },
            { 60, 127, -21.16 },
            { 84, 127, -24.34 },
            { 108, 127, -31.06 },
        };
        double worst = 0.0;
        for (const auto& pin : pins)
            worst = std::max (worst, std::abs (meter (pin.key, pin.vel, 1.0f) - pin.db));
        std::printf ("  pinned --calibrate 1 curve: worst deviation %.3f dB over %d points\n", worst, (int) (sizeof (pins) / sizeof (pins[0])));
        CHECK (worst <= 0.3, "II's level curve moved (re-run Tools/check_loudness.py, then re-pin)");
    }

    // (b) tineLevelDb is finite and smooth
    {
        bool finite = true;
        double step = 0.0;
        for (int k = 0; k <= 127; ++k)
            for (int v = 1; v <= 127; ++v)
                finite = finite && std::isfinite (PianoVoice::tineLevelDb (k, (float) v / 127.0f));
        // adjacent keys at every anchor velocity differ by at most 1 dB, and the V80 curve is smooth (rms second difference)
        for (int v : { 30, 50, 80, 110, 127 })
            for (int k = 21; k < 108; ++k)
                step = std::max (step, (double) std::abs (PianoVoice::tineLevelDb (k + 1, (float) v / 127.0f) - PianoVoice::tineLevelDb (k, (float) v / 127.0f)));
        double sum2 = 0.0;
        for (int k = 21; k + 2 <= 108; ++k)
        {
            const double d2 = PianoVoice::tineLevelDb (k + 2, 80.0f / 127.0f) - 2.0 * PianoVoice::tineLevelDb (k + 1, 80.0f / 127.0f)
                            + PianoVoice::tineLevelDb (k, 80.0f / 127.0f);
            sum2 += d2 * d2;
        }
        const double rms2 = std::sqrt (sum2 / 86.0);
        std::printf ("  tineLevelDb: finite %d, largest step between adjacent keys %.2f dB, V80 rms second difference %.3f dB\n", finite ? 1 : 0, step, rms2);
        CHECK (finite, "tineLevelDb is finite at every key and velocity");
        // the table is smoothed across keys like Piano I's curve: no copy of the loudness model's band-edge staircase
        CHECK (step <= 1.0, "tineLevelDb changes by at most 1 dB between adjacent keys at V30/50/80/110/127");
        CHECK (rms2 <= 0.2, "tineLevelDb at V80 has an rms second difference of at most 0.2 dB");
    }

    // (c) dynamics: the level rises with velocity at every pinned key
    {
        bool monotone = true;
        for (int k : { 21, 45, 60, 84, 108 })
        {
            const double a = meter (k, 30, 1.0f), b = meter (k, 80, 1.0f), c = meter (k, 127, 1.0f);
            std::printf ("  key %3d: V30 %.1f, V80 %.1f, V127 %.1f dB\n", k, a, b, c);
            monotone = monotone && a < b && b < c;
        }
        CHECK (monotone, "II's level rises with velocity");
    }

    // (d) headroom: II's V127 per-channel peak at the factory width is no higher than Piano I's loudest
    {
        auto peak = [] (int key, float character) {
            PetrichorEngine e;
            EngineParams p = dryParams();
            p.resonance = 0.0f;
            p.stereoWidth = 0.7f;
            p.masterDb = -12.0f;
            p.character = character;
            e.setParams (p);   // before prepare(): the smoothed gains start settled at these values
            e.prepare (kFs, 256);
            e.setParams (p);
            std::vector<float> l, r;
            render (e, 1.0, l, r, [&] (size_t pos) { if (pos == 0) e.noteOn (key, 127); });
            float m = 0.0f;
            for (size_t i = 0; i < l.size(); ++i)
                m = std::max ({ m, std::abs (l[i]), std::abs (r[i]) });
            return (double) m * 3.98107;   // back to master 0 dB (below the knee the master is linear)
        };
        double capI = 0.0, worstII = 0.0;
        for (int k = 83; k <= 88; ++k)
            capI = std::max (capI, peak (k, 0.0f));
        int kWorst = 0;
        for (int k = 21; k <= 108; k += 3)
        {
            const double pk = peak (k, 1.0f);
            if (pk > worstII) { worstII = pk; kWorst = k; }
        }
        std::printf ("  V127 peak per channel at width 0.7: II %.3f (key %d), Piano I's loudest region %.3f\n", worstII, kWorst, capI);
        CHECK (worstII <= capI, "II's loudest single note peaks no higher than Piano I's");
    }

    // (e) the bass spectrum: below C4 the bark counts in frequency, so A0's 4th partial stands well above its
    //     (cabinet-filtered) fundamental; from C4 up the law is the per-partial one it always was
    {
        auto partials = [] (int key, double f1, int n) {
            PianoVoice v;
            v.prepare (kFs, 3);
            StrikeSettings s;
            s.character = 1.0f;
            s.crackLevel = 0.0f;
            s.multipath = 0.0f;
            s.absorption = 0.0f;
            v.strike (key, 80.0f / 127.0f, s);
            std::vector<float> out ((size_t) (1.5 * kFs));
            WindState calm;
            VoiceWindSettings ws;
            for (size_t pos = 0; pos < out.size(); pos += 32)
            {
                v.controlTick (calm, ws, 0.0f, 32.0f / (float) kFs);
                v.render (out.data() + pos, (int) std::min<size_t> (32, out.size() - pos));
            }
            const size_t nfft = 1 << 16;
            const auto m = magnitudeSpectrum (out, 500, nfft);
            std::vector<double> a;
            for (int i = 1; i <= n; ++i)
            {
                const double fi = peakHz (m, kFs, nfft, i * f1 * 0.97, i * f1 * 1.03);
                a.push_back (m[(size_t) std::lround (fi * (double) nfft / kFs)]);
            }
            return a;
        };
        const auto bass = partials (21, 27.5, 4);
        const double fourth = 20.0 * std::log10 (bass[3] / bass[0]);
        const auto mid = partials (60, 261.63, 2);
        const double second = 20.0 * std::log10 (mid[1] / mid[0]);
        std::printf ("  A0 V80: 4th partial %.1f dB re the fundamental; C4: 2nd/1st %.1f dB\n", fourth, second);
        CHECK (fourth >= 8.0, "II's low notes carry their upper partials (A0: the 4th stands 8 dB above the fundamental)");
        CHECK (std::abs (second - (-18.4)) <= 0.7, "C4's 2nd partial keeps the bark law it had (-18.4 dB re the fundamental)");
    }
}

void testStabilityAndSilence()
{
    std::printf ("Engine stability\n");
    {
        PetrichorEngine e;
        e.prepare (kFs, 512);
        EngineParams p;
        p.rainLevel = 0.0f;
        p.windAir = 0.0f;
        e.setParams (p);
        std::vector<float> l, r;
        render (e, 1.0, l, r);
        CHECK (energy (l, 0, l.size()) == 0.0 && energy (r, 0, r.size()) == 0.0, "silent when idle");
    }
    {
        PetrichorEngine e;
        e.prepare (96000.0, 512);
        EngineParams p;
        p.windSpeedMs = 30.0f; p.turbulence = 1.0f; p.windPitch = 1.0f; p.windTimbre = 1.0f; p.windAir = 1.0f; p.windBlend = 0.5f;
        p.rainBlend = 0.5f; p.rainFollow = 1.0f; p.character = 0.5f; p.resonance = 1.0f;
        p.rainRateMMh = 150.0f; p.rainCoupling = 1.0f; p.rainLevel = 1.0f; p.rainSurface = 1.0f;
        p.rumbleMix = 1.0f; p.rumbleDecayS = 12.0f; p.crackLevel = 1.0f; p.sustain = 3.0f; p.hammerHardness = 1.0f;
        p.stormFollow = 1.0f;
        e.setParams (p);
        Rng rng (3);
        std::vector<float> l, r;
        render (e, 12.0, l, r, [&] (size_t pos) {
            if (pos % 2048 == 0) e.noteOn (21 + (int) (rng.uniform() * 88), 1 + (int) (rng.uniform() * 126));
            if (pos % 3072 == 0) e.noteOff (21 + (int) (rng.uniform() * 88));
            if (pos % 96000 == 0) e.setSustainPedal ((pos / 96000) % 2 == 0);
        });
        bool finite = true;
        float peak = 0.0f;
        for (size_t i = 0; i < l.size(); ++i)
        {
            finite &= std::isfinite (l[i]) && std::isfinite (r[i]);
            peak = std::max ({ peak, std::abs (l[i]), std::abs (r[i]) });
        }
        CHECK (finite, "NaN/inf in output");
        CHECK (peak <= 1.0f, "peak %f", peak);
        std::printf ("  extreme settings, 96 kHz, 12 s: finite=%d peak=%.3f voices=%d\n", (int) finite, peak, e.getTelemetry().activeVoices);
    }
}

//==============================================================================
// Piano I's release (plan 2.6, B11): the measured dampers, the release noise and the pedal's sound.

/** RMS level (dB) of the mid signal over [from, from + length) samples. */
double levelDb (const std::vector<float>& l, const std::vector<float>& r, size_t from, size_t length)
{
    double e = 0.0;
    for (size_t i = from; i < std::min (from + length, l.size()); ++i)
    {
        const double m = 0.5 * ((double) l[i] + (double) r[i]);
        e += m * m;
    }
    return 10.0 * std::log10 (e / (double) length + 1e-30);
}

void testRelease()
{
    std::printf ("Piano I's release: dampers, release noise, pedal\n");
    const auto& pm = PianoModel::instance();
    CHECK (pm.hasRelease(), "the blob holds the release (RELS)");
    if (! pm.hasRelease())
        return;
    CHECK (pm.firstUndampedKey() == 90, "the data's first undamped key is F#6 (%d), as the voice assumes", pm.firstUndampedKey());
    bool ratesOk = true;
    float lo = 1e9f, hi = 0.0f;
    for (int key = 21; key <= 108; ++key)
        for (float hz : { 200.0f, 3000.0f })
        {
            const float rate = pm.damperRate (key, hz);
            ratesOk &= key < 90 ? (rate > 1.0f && rate < 40.0f) : rate == 0.0f;
            if (key < 90) { lo = std::min (lo, rate); hi = std::max (hi, rate); }
        }
    CHECK (ratesOk, "damper rates: 1..40 /s below F#6 (%.1f..%.1f), none from there up", lo, hi);
    CHECK (pm.damperRate (20, 200.0f) < 0.0f && pm.damperRate (109, 200.0f) < 0.0f, "no rates outside the keyboard");
    int atoms = 0;
    for (int key = 21; key <= 108; ++key)
        atoms += pm.releaseAtomCount (key) > 0 ? 1 : 0;
    CHECK (atoms == 88 && pm.maxReleaseAtoms() <= 120 && pm.maxReleaseLocals() <= 16,
           "release noise for 88 keys (%d), at most 120 atoms (%d, the 2 %% budget) and 16 local modes (%d) each", atoms, pm.maxReleaseAtoms(),
           pm.maxReleaseLocals());
    int downs = 0, ups = 0;
    for (int t = 0; t < pm.pedalTables(); ++t)
    {
        downs += pm.pedalKind (t) == PianoModel::kPedalDown ? 1 : 0;
        ups += pm.pedalKind (t) == PianoModel::kPedalUp ? 1 : 0;
        CHECK (pm.pedalModeCount (t) > 0 && pm.pedalModeCount (t) <= 256, "pedal table %d: %d modes", t, pm.pedalModeCount (t));
    }
    CHECK (downs == 2 && ups == 2, "two pedal-down and two pedal-up recordings (%d, %d)", downs, ups);

    EngineParams p = dryParams();
    p.resonance = 0.0f;                                    // the free strings would ring with the pedal's sound
    const size_t off = (size_t) kFs;                       // the release after 1 s (a block boundary of render())
    bool harmOn = true;                                     // the release string resonance (B18) with the noise
    auto play = [&] (int key, int velocity, bool release, bool noise, bool classes, float character, std::vector<float>& l,
                     std::vector<float>& r, double seconds = 2.0)
    {
        PetrichorEngine e;
        EngineParams q = p;
        q.character = character;
        e.setParams (q);
        e.prepare (kFs, 512);
        e.setParams (q);
        e.setModelClasses (classes, classes);
        e.setModelNoises (noise, noise);
        e.setReleaseResonance (harmOn && noise, true);     // the release's sounds: noise and resonance together
        render (e, seconds, l, r, [&] (size_t pos) {
            if (pos == 0) e.noteOn (key, velocity);
            if (release && pos == off) e.noteOff (key);
        });
    };

    // R4: a damped key falls >= 20 dB within its fitted time 20 / (8.69 x rate); the strings alone (the body rings on).
    for (int key : { 33, 60, 84 })
    {
        std::vector<float> l, r;
        play (key, 100, true, false, false, 0.0f, l, r);
        const float rate = std::min (pm.damperRate (key, 200.0f), pm.damperRate (key, 3000.0f));
        const double t20 = 20.0 / (8.686 * (double) rate);
        const size_t w = (size_t) (0.05 * kFs);
        const double before = levelDb (l, r, off - w, w), after = levelDb (l, r, off + (size_t) (t20 * kFs), w);
        CHECK (before - after >= 20.0, "key %d: the damper takes %.1f dB off in its fitted %.2f s", key, before - after, t20);
        std::printf ("  damped key %d: %.1f dB off in its fitted %.3f s\n", key, before - after, t20);
    }
    // R4: an undamped key (C7) loses < 1 dB in the 100 ms after its release against the held note (Piano I, all of it).
    for (bool noise : { false, true })
    {
        std::vector<float> lh, rh, lr, rr;
        play (96, 100, false, noise, true, 0.0f, lh, rh);
        play (96, 100, true, noise, true, 0.0f, lr, rr);
        const size_t w = (size_t) (0.1 * kFs);
        const double loss = levelDb (lh, rh, off, w) - levelDb (lr, rr, off, w);
        CHECK (loss < 1.0, "key 96 (undamped, release noise %s): %.2f dB lost in the 100 ms after the release", noise ? "on" : "off", loss);
        std::printf ("  undamped key 96, release noise %s: %+.2f dB lost in the 100 ms after the release\n", noise ? "on" : "off", loss);
    }

    // The release noise is its atoms' and local modes' own exponentials from their starts, an atom with an extra decay
    // ringing at its pole's decay + the extra (no staircase, which would put sidebands at +-375 Hz around its pole):
    // PianoBody alone against a double-precision synthesis from the model.
    for (int key : { 60, 96 })
    {
        PianoBody body;
        body.prepare (kFs);
        body.setStereoWidth (0.7f);                             // the recorded image: the channels pass as they are
        BodyRelease rel;
        rel.valid = true;
        rel.key = key;
        rel.gain = 0.25f;
        body.release (rel);
        const size_t n = (size_t) (0.5 * kFs);
        std::vector<float> bl (n), br (n);
        for (size_t pos = 0; pos < n; pos += 32)
        {
            body.render (bl.data() + pos, br.data() + pos, (int) std::min<size_t> (32, n - pos));
            body.controlTick();
        }
        std::vector<double> yl (n, 0.0), yr (n, 0.0);
        const size_t stepSamples = (size_t) std::llround (pm.releaseStep() * kFs);
        // The table ends where its recording does: from there every mode fades at kEndRate on top of its decay
        // (the pool from the start of that 32-sample chunk, as it renders whole chunks).
        const size_t end = (size_t) std::llround (pm.releaseSeconds (key) * kFs);
        auto add = [&] (double sigma, double hz, std::complex<float> aL, std::complex<float> aR, int startSteps, bool pool)
        {
            const size_t from = (size_t) startSteps * stepSamples, fadeAt = pool ? end / 32 * 32 : end;
            if (! (hz < 0.49 * kFs) || from >= end)
                return;
            const std::complex<double> rot = std::exp (std::complex<double> (-sigma / kFs, 2.0 * M_PI * hz / kFs));
            const double fade = std::exp (-PianoBody::kEndRate / kFs);
            std::complex<double> zl (aL.real(), aL.imag()), zr (aR.real(), aR.imag());
            for (size_t i = from; i < n; ++i)
            {
                yl[i] += 0.25 * zl.real();
                yr[i] += 0.25 * zr.real();
                zl *= rot;
                zr *= rot;
                if (i >= fadeAt)
                {
                    zl *= fade;
                    zr *= fade;
                }
            }
        };
        int extra = 0;
        for (int i = 0; i < pm.releaseAtomCount (key); ++i)
        {
            const auto a = pm.releaseAtom (key, i);
            if (pm.bodyKind (a.pole) == PianoModel::kBodyNoiseFloor)
                continue;
            extra += a.extra > 0.0f ? 1 : 0;
            add ((double) pm.bodyDecay (a.pole) + (double) a.extra, (double) pm.bodyFreq (a.pole), a.amp[0], a.amp[1], a.startSteps,
                 a.extra > 0.0f);
        }
        for (int i = 0; i < pm.releaseLocalCount (key); ++i)
        {
            const auto m = pm.releaseLocal (key, i);
            add ((double) m.decay, (double) m.freq, m.amp[0], m.amp[1], m.startSteps, true);
        }
        double e = 0, d = 0;
        for (size_t i = 0; i < n; ++i)
        {
            e += yl[i] * yl[i] + yr[i] * yr[i];
            d += (bl[i] - yl[i]) * (bl[i] - yl[i]) + (br[i] - yr[i]) * (br[i] - yr[i]);
        }
        const double nullDb = 10.0 * std::log10 (d / std::max (e, 1e-30));
        CHECK (e > 0.0 && nullDb < -55.0, "key %d: the release noise is its atoms' smooth exponentials (null %.1f dB)", key, nullDb);
        std::printf ("  key %d: release noise (%d atoms, %d with an extra decay, %d local modes) vs its exponentials: null %.1f dB\n",
                     key, pm.releaseAtomCount (key), extra, pm.releaseLocalCount (key), nullDb);
    }

    // The release noise in the engine is the body's at the SFZ's level: 10^((-37 - 2 age) / 20) x track(v) x I's gain
    // (the string resonance off: testReleaseResonance holds it to its own rule).
    harmOn = false;
    for (int velocity : { 127, 64 })
    {
        std::vector<float> l1, r1, l0, r0;
        play (60, velocity, true, true, true, 0.0f, l1, r1, 1.6);
        play (60, velocity, true, false, true, 0.0f, l0, r0, 1.6);
        PianoBody body;
        body.prepare (kFs);
        body.setStereoWidth (p.stereoWidth);
        BodyRelease rel;
        rel.valid = true;
        rel.key = 60;
        rel.gain = 1.0f;
        body.release (rel);
        const size_t n = l1.size() - off;
        std::vector<float> bl (n), br (n);
        for (size_t pos = 0; pos < n; pos += 32)
        {
            body.render (bl.data() + pos, br.data() + pos, (int) std::min<size_t> (32, n - pos));
            body.controlTick();
        }
        const auto rule = pm.releaseRule();
        const double v = velocity / 127.0, soft = 1.0 - v * v;
        const double age = (double) off / kFs;
        const double g = std::pow (10.0, ((double) rule.volumeDb - (double) rule.ageDbPerSecond * age + (double) PianoVoice::modelGainDb()
                                          + (double) p.pianoLevelDb) / 20.0)
                         * (1.0 - rule.releaseVeltrack * soft) / (1.0 - rule.noteVeltrack * soft);
        double e = 0, d = 0;
        for (size_t i = 0; i < n; ++i)
        {
            const double x = (double) l1[off + i] - (double) l0[off + i], y = g * (double) bl[i];
            e += x * x;
            d += (x - y) * (x - y);
        }
        const double nullDb = 10.0 * std::log10 (d / std::max (e, 1e-30));
        CHECK (e > 0.0 && nullDb < -30.0, "V%d: the release noise is the body's at the SFZ's level (null %.1f dB)", velocity, nullDb);
        std::printf ("  V%d: release noise vs the body at the SFZ level: null %.1f dB\n", velocity, nullDb);
        std::vector<float> l2, r2, l3, r3;
        play (60, velocity, false, true, true, 0.0f, l2, r2, 1.6);
        play (60, velocity, false, false, true, 0.0f, l3, r3, 1.6);
        CHECK (l2 == l3 && r2 == r3, "V%d: no release, no noise", velocity);
    }
    harmOn = true;
    {   // A key whose note has fallen silent still makes its release noise (the SFZ plays rel<n> at every release):
        // A7 at V 60 held 3 s, its voice idle before the note-off; the noise is the body's at the rule's level for
        // that age, once.
        const int key = 105, velocity = 60;
        const size_t at = (size_t) (3.0 * kFs);             // a block boundary of render()
        int activeBefore = -1;
        auto run = [&] (bool noise, std::vector<float>& l, std::vector<float>& r)
        {
            PetrichorEngine e;
            e.setParams (p);
            e.prepare (kFs, 512);
            e.setParams (p);
            e.setModelNoises (noise, noise);
            render (e, 3.5, l, r, [&] (size_t pos) {
                if (pos == 0) e.noteOn (key, velocity);
                if (pos == at)
                {
                    activeBefore = e.getTelemetry().activeVoices;
                    e.noteOff (key);
                    e.noteOff (key);                        // a second note-off plays nothing more
                }
            });
        };
        std::vector<float> l1, r1, l0, r0;
        run (true, l1, r1);
        run (false, l0, r0);
        PianoBody body;
        body.prepare (kFs);
        body.setStereoWidth (p.stereoWidth);
        BodyRelease rel;
        rel.valid = true;
        rel.key = key;
        rel.gain = 1.0f;
        body.release (rel);
        const size_t n = l1.size() - at;
        std::vector<float> bl (n), br (n);
        for (size_t pos = 0; pos < n; pos += 32)
        {
            body.render (bl.data() + pos, br.data() + pos, (int) std::min<size_t> (32, n - pos));
            body.controlTick();
        }
        const auto rule = pm.releaseRule();
        const double v = velocity / 127.0, soft = 1.0 - v * v;
        const double g = std::pow (10.0, ((double) rule.volumeDb - (double) rule.ageDbPerSecond * 3.0 + (double) PianoVoice::modelGainDb()
                                          + (double) p.pianoLevelDb) / 20.0)
                         * (1.0 - rule.releaseVeltrack * soft) / (1.0 - rule.noteVeltrack * soft);
        double e = 0, d = 0;
        for (size_t i = 0; i < n; ++i)
        {
            const double x = (double) l1[at + i] - (double) l0[at + i], y = g * (double) bl[i];
            e += x * x;
            d += (x - y) * (x - y);
        }
        const double nullDb = 10.0 * std::log10 (d / std::max (e, 1e-30));
        CHECK (activeBefore == 0 && e > 0.0 && nullDb < -30.0,
               "a silent key's release still plays its noise at the SFZ's level (voices before %d, null %.1f dB)", activeBefore, nullDb);
        std::printf ("  key %d V%d held 3 s, voice idle (%d active): release noise vs the body at the SFZ level: null %.1f dB\n",
                     key, velocity, activeBefore, nullDb);
    }
    {   // Piano II: no release noise, no pedal sound; the body stays idle.
        PetrichorEngine e;
        EngineParams q = p;
        q.character = 1.0f;
        e.setParams (q);
        e.prepare (kFs, 512);
        std::vector<float> l, r;
        render (e, 0.5, l, r, [&] (size_t pos) {
            if (pos == 0) { e.noteOn (60, 100); e.setSustainPedal (true); }
            if (pos == 12800) { e.setSustainPedal (false); e.noteOff (60); }
        });
        CHECK (e.getBody().isIdle(), "Piano II: the body stays idle at the release and on the pedal");
    }
    {   // The pedal alone: one of the two recordings of each kind, at its volume x I's gain; deterministic.
        auto pedalRun = [&] (std::vector<float>& l, std::vector<float>& r)
        {
            PetrichorEngine e;
            e.setParams (p);
            e.prepare (kFs, 512);
            e.setParams (p);
            render (e, 1.0, l, r, [&] (size_t pos) { if (pos == 0) e.setSustainPedal (true); });
        };
        std::vector<float> l, r, l2, r2;
        pedalRun (l, r);
        pedalRun (l2, r2);
        CHECK (l == l2 && r == r2 && energy (l, 0, l.size()) > 0.0, "the pedal sounds, the same in every run");
        double best = 0.0;
        for (int t = 0; t < pm.pedalTables(); ++t)
        {
            if (pm.pedalKind (t) != PianoModel::kPedalDown)
                continue;
            PianoBody body;
            body.prepare (kFs);
            body.setStereoWidth (p.stereoWidth);
            body.pedal (t, (float) std::pow (10.0, (PianoVoice::modelGainDb() + pm.pedalVolumeDb (t) + p.pianoLevelDb) / 20.0));
            std::vector<float> bl (l.size()), br (l.size());
            for (size_t pos = 0; pos < l.size(); pos += 32)
            {
                body.render (bl.data() + pos, br.data() + pos, (int) std::min<size_t> (32, l.size() - pos));
                body.controlTick();
            }
            double e = 0, d = 0;
            for (size_t i = 0; i < l.size(); ++i)
            {
                e += (double) l[i] * l[i];
                d += ((double) l[i] - bl[i]) * ((double) l[i] - bl[i]);
            }
            best = std::min (best, 10.0 * std::log10 (d / std::max (e, 1e-30)));
        }
        CHECK (best < -40.0, "pedal down plays a pedalD recording's modes at the SFZ's -20 dB (null %.1f dB)", best);
        std::printf ("  pedal down vs a pedalD table: null %.1f dB\n", best);
    }
}

//==============================================================================
// PianoModel (blob version 2): decoded values against Python's decoder, corrupt blobs, zone and layer helpers.

std::vector<std::uint8_t> embeddedModelBytes()
{
    std::vector<std::uint8_t> b (data::pianoModelBytes);
    for (size_t i = 0; i < b.size(); ++i)
        b[i] = (std::uint8_t) ((data::pianoModelWords[i >> 2] >> (8u * (unsigned) (i & 3u))) & 0xFFu);
    return b;
}

void testReleaseResonance()
{
    std::printf ("Piano I's release string resonance (HARM) and the damper on the body bank (B18)\n");
    const auto& pm = PianoModel::instance();
    CHECK (pm.harmTables() == 69, "the blob holds the SFZ's 69 harm tables (harmL, harmS, harmV3 x 23 zones): %d", pm.harmTables());
    if (pm.harmTables() == 0)
        return;
    bool regionsOk = true;
    for (int key = 21; key <= 108; ++key)
        for (int velocity : { 1, 44, 45, 127 })
        {
            int t[4] = { -1, -1, -1, -1 };
            const int n = pm.harmTablesFor (key, velocity, t, 4);
            if (key > 88)
                regionsOk &= n == 0;
            else
                regionsOk &= n == 2 && pm.harmSet (t[0]) == (velocity >= 45 ? PianoModel::kHarmL : PianoModel::kHarmS)
                             && pm.harmSet (t[1]) == PianoModel::kHarmV3 && std::abs (pm.harmZone (t[0]) - key) <= 1
                             && pm.harmZone (t[1]) == pm.harmZone (t[0]);
        }
    CHECK (regionsOk, "every release of keys 21-88 plays its zone's harmL (velocity >= 45) or harmS, and harmV3; none above");

    EngineParams p = dryParams();
    p.resonance = 0.0f;
    const size_t off = 188 * 128;                          // the release after 0.501 s (a block boundary of render())
    auto play = [&] (int key, int velocity, bool harm, bool damp, bool noise, std::vector<float>& l, std::vector<float>& r,
                     double seconds = 1.6)
    {
        PetrichorEngine e;
        e.setParams (p);
        e.prepare (kFs, 512);
        e.setParams (p);
        e.setModelNoises (noise, noise);
        e.setReleaseResonance (harm, damp);
        render (e, seconds, l, r, [&] (size_t pos) {
            if (pos == 0) e.noteOn (key, velocity);
            if (pos == off) e.noteOff (key);
        });
    };

    // The resonance in the engine is the body's tables at the SFZ's level for their regions:
    // 10^((volume - rt_decay age) / 20) x track(v) / track_note(v) x I's gain.
    for (int velocity : { 100, 40 })
    {
        const int key = 57;
        std::vector<float> l1, r1, l0, r0;
        play (key, velocity, true, true, true, l1, r1);
        play (key, velocity, false, true, true, l0, r0);
        CHECK (std::equal (l1.begin(), l1.begin() + (std::ptrdiff_t) off, l0.begin()), "V%d: nothing before the release", velocity);
        int t[2];
        const int tables = pm.harmTablesFor (key, velocity, t, 2);
        const size_t n = l1.size() - off;
        std::vector<double> yl (n, 0.0), yr (n, 0.0);
        for (int j = 0; j < tables; ++j)
        {
            PianoBody body;
            body.prepare (kFs);
            body.setStereoWidth (p.stereoWidth);
            BodyRelease rel;
            rel.valid = true;
            rel.key = key;
            rel.harmCount = 1;
            rel.harm[0] = t[j];
            rel.harmGain[0] = 1.0f;
            body.release (rel);
            std::vector<float> bl (n), br (n);
            for (size_t pos = 0; pos < n; pos += 32)
            {
                body.render (bl.data() + pos, br.data() + pos, (int) std::min<size_t> (32, n - pos));
                body.controlTick();
            }
            const auto rule = pm.harmRule (t[j]);
            const double v = velocity / 127.0, soft = 1.0 - v * v;
            const double age = (double) off / kFs;
            const double g = std::pow (10.0, ((double) rule.volumeDb - (double) rule.ageDbPerSecond * age
                                              + (double) PianoVoice::modelGainDb() + (double) p.pianoLevelDb) / 20.0)
                             * (1.0 - rule.veltrack * soft) / (1.0 - pm.harmNoteVeltrack() * soft);
            for (size_t i = 0; i < n; ++i)
            {
                yl[i] += g * (double) bl[i];
                yr[i] += g * (double) br[i];
            }
        }
        double e = 0, d = 0;
        for (size_t i = 0; i < n; ++i)
        {
            const double x = (double) l1[off + i] - (double) l0[off + i];
            e += x * x;
            d += (x - yl[i]) * (x - yl[i]);
        }
        const double nullDb = 10.0 * std::log10 (d / std::max (e, 1e-30));
        CHECK (tables == 2 && e > 0.0 && nullDb < -55.0, "key %d V%d: the string resonance is its %d tables at the SFZ's level (null %.1f dB)",
               key, velocity, tables, nullDb);
        std::printf ("  key %d V%d: harm%s + harmV3 vs the body's tables at the SFZ level: null %.1f dB\n", key, velocity,
                     velocity >= 45 ? "L" : "S", nullDb);
    }

    // The damper takes the voice's share of the body bank with it (the SFZ fades the whole note): with the release
    // tables off, the note after its release against the same note with the bank left ringing.
    for (int key : { 33, 57, 81 })
    {
        std::vector<float> ld, rd, lk, rk;
        play (key, 100, false, true, false, ld, rd);
        play (key, 100, false, false, false, lk, rk);
        CHECK (std::equal (ld.begin(), ld.begin() + (std::ptrdiff_t) off, lk.begin()), "key %d: the share changes nothing before the release", key);
        const size_t w = (size_t) (0.1 * kFs);
        const double held = levelDb (ld, rd, off - w, w);
        const double damped = levelDb (ld, rd, off + (size_t) (0.5 * kFs), w), kept = levelDb (lk, rk, off + (size_t) (0.5 * kFs), w);
        // The strings fall 9 / T: 39 dB in 0.5 s; the bank's share as well, so the note falls at least 35 dB.
        CHECK (held - damped > 35.0 && kept - damped > 3.0, "key %d: 0.5 s after the release the note is %.1f dB down (bank left ringing: %.1f)",
               key, held - damped, held - kept);
        std::printf ("  key %d V100: 0.5 s after the release %.1f dB under the held note (%.1f with the body bank left ringing)\n",
                     key, held - damped, held - kept);
    }
}

void testPianoModelRoundTrip()
{
    std::printf ("PianoModel round trip (Python decode vs C++ decode)\n");
    const auto& pm = PianoModel::instance();
    CHECK (pm.isValid(), "the embedded blob must parse");
    CHECK (std::string (pm.credit()).find ("Alexander Holm") != std::string::npos, "credit '%s'", pm.credit());
#ifdef PETRICHOR_MODEL_DUMP
    // Tests/../build/generated/piano_model_dump.txt: Tools/hybrid/resynth/blob.py dump --keys 21 60 75 --text (A0, C4, D#5)
    std::ifstream in (PETRICHOR_MODEL_DUMP);
    std::string word;
    int anchorsInDump = 0;
    if (! (in >> word >> anchorsInDump) || word != "anchors")
    {
        CHECK (false, "cannot read %s", PETRICHOR_MODEL_DUMP);
        return;
    }
    CHECK (anchorsInDump == 3, "dump holds %d anchors", anchorsInDump);
    double worstRel = 0, worstDb = 0, worstDeg = 0;
    long values = 0;
    for (int n = 0; n < anchorsInDump; ++n)
    {
        int key = 0, modes = 0;
        double f1 = 0, level = 0;
        in >> word >> key >> f1 >> level >> modes;
        int semis = 0;
        const int a = pm.nearestAnchor (key, semis);
        CHECK (a >= 0 && semis == 0 && pm.anchorKey (a) == key, "anchor %d", key);
        CHECK (pm.modeCount (a) == modes, "key %d: %d modes vs %d", key, pm.modeCount (a), modes);
        CHECK (std::abs (pm.f1 (a) / f1 - 1.0) < 1e-6 && std::abs (pm.levelDb (a) - level) < 1e-4, "key %d f1/level", key);
        for (int m = 0; m < modes && in; ++m)
        {
            int partial = 0, flags = 0;
            double ratio = 0, decay = 0;
            in >> partial >> flags >> ratio >> decay;
            CHECK (pm.partial (a, m) == partial && pm.flags (a, m) == flags, "key %d mode %d partial/flags", key, m);
            worstRel = std::max ({ worstRel, std::abs (pm.ratio (a, m) / ratio - 1.0),
                                   decay > 0 ? std::abs (pm.decay (a, m) / decay - 1.0) : std::abs (pm.decay (a, m)) });
            for (int layer = 0; layer < PianoModel::kLayers; ++layer)
                for (int ch = 0; ch < 2; ++ch)
                {
                    std::string dbText;
                    double deg = 0;
                    in >> dbText >> deg;
                    const std::complex<double> c = pm.amplitude (a, m, layer, ch);
                    ++values;
                    if (dbText == "-inf")
                    {
                        CHECK (std::abs (c) == 0.0, "key %d mode %d silent value is %g", key, m, std::abs (c));
                        continue;
                    }
                    const double db = std::stod (dbText);
                    worstDb = std::max (worstDb, std::abs (20.0 * std::log10 (std::abs (c)) - db));
                    double d = std::abs (std::arg (c) * 180.0 / M_PI - deg);
                    worstDeg = std::max (worstDeg, std::min (d, 360.0 - d));
                }
        }
    }
    CHECK (in.good() || in.eof(), "dump parse error");
    std::printf ("  %ld amplitudes: worst f/f1 & decay relative %.2e, magnitude %.5f dB, phase %.5f deg\n", values, worstRel, worstDb, worstDeg);
    CHECK (worstRel <= 1e-4, "frequency/decay relative %g", worstRel);
    CHECK (worstDb <= 0.01, "magnitude %g dB", worstDb);
    CHECK (worstDeg <= 0.01, "phase %g deg", worstDeg);
#else
    std::printf ("  SKIPPED: no Python at configure time, so no reference dump (the checks above still ran)\n");
#endif
}

void testPianoModelCorrupt()
{
    std::printf ("PianoModel corrupt blobs\n");
    const std::vector<std::uint8_t> good = embeddedModelBytes();
    PianoModel ok;
    ok.load (good.data(), good.size());
    CHECK (ok.isValid(), "unmodified copy must parse");

    // Touches every lookup, including out-of-range ones; must neither crash nor read outside the model.
    auto probe = [] (const PianoModel& pm)
    {
        double sink = 0;
        for (int a = -2; a < pm.numAnchors() + 2; ++a)
            for (int m = -1; m < pm.modeCount (a) + 1; m += 7)
            {
                sink += pm.ratio (a, m) + pm.decay (a, m) + pm.partial (a, m) + pm.f1 (a) + pm.levelDb (a);
                for (int l = -1; l < 17; l += 5)
                    sink += std::abs (pm.amplitude (a, m, l, 0)) + std::abs (pm.amplitude (a, m, l, 3));
                sink += std::abs (pm.amplitudeAt (a, m, pm.layerBlend (50.5f), 1));
            }
        int d = 0;
        sink += pm.nearestAnchor (60, d);
        for (int key = -1; key < 130; key += 3)
        {
            sink += pm.damperRate (key, 500.0f) + pm.damperRate (key, 5000.0f);
            for (int i = -1; i < pm.releaseAtomCount (key) + 1; i += 37)
                sink += std::abs (pm.releaseAtom (key, i).amp[0]) + pm.releaseAtom (key, i).extra;
            for (int i = -1; i < pm.releaseLocalCount (key) + 1; ++i)
                sink += std::abs (pm.releaseLocal (key, i).amp[1]) + pm.releaseLocal (key, i).freq;
        }
        for (int t = -1; t < pm.pedalTables() + 1; ++t)
            for (int i = -1; i < pm.pedalModeCount (t) + 1; i += 11)
                sink += std::abs (pm.pedalMode (t, i).amp[0]) + pm.pedalMode (t, i).decay + pm.pedalVolumeDb (t);
        return std::isfinite (sink);
    };
    CHECK (probe (ok), "probe on the good model");

    auto rejected = [&] (const char* what, std::vector<std::uint8_t> b)
    {
        PianoModel pm;
        pm.load (b.data(), b.size());
        CHECK (! pm.isValid(), "%s must be rejected", what);
        CHECK (pm.numAnchors() == 0 && probe (pm), "%s: lookups on the invalid model", what);
    };
    auto put32 = [] (std::vector<std::uint8_t>& b, size_t at, std::uint32_t v) { for (int i = 0; i < 4; ++i) b[at + (size_t) i] = (std::uint8_t) (v >> (8 * i)); };

    for (size_t n : { (size_t) 0, (size_t) 3, (size_t) 7, (size_t) 8, (size_t) 11, (size_t) 47, (size_t) 100, good.size() / 2, good.size() - 1 })
        rejected ("a truncated blob", std::vector<std::uint8_t> (good.begin(), good.begin() + (long) n));
    { auto b = good; b[0] = 'X'; rejected ("a wrong magic", b); }
    { auto b = good; b[8] = 'H'; b[9] = 'E'; b[10] = 'A'; b[11] = 'X'; rejected ("a wrong HEAD tag (HEAD missing)", b); }
    { auto b = good; put32 (b, 12, 0xFFFFFFFFu); rejected ("an absurd HEAD length", b); }
    { auto b = good; put32 (b, 4, (std::uint32_t) b.size() + 4); rejected ("a wrong total length", b); }
    { auto b = good; b.push_back (0); rejected ("trailing bytes", b); }
    { auto b = good; put32 (b, 8 + 8 + 40 + 8, 0x7FFFFFFFu); rejected ("an absurd anchor count in KEYS", b); }
    { auto b = good; b[8 + 8 + 4] = 7; rejected ("a wrong layer count", b); }
    {   // KEYS: first anchor claims one mode more than STRG holds
        auto b = good;
        const size_t keys = 8 + 8 + 40 + 8 + 4;
        b[keys + 2] = (std::uint8_t) (b[keys + 2] + 1);
        rejected ("a mode count that disagrees with STRG", b);
    }

    // Seeded byte flips over the whole file: valid or not, never a crash, and valid models stay probe-safe.
    std::uint32_t rng = 12345u;
    auto next = [&] { rng = rng * 1664525u + 1013904223u; return rng >> 8; };
    int stillValid = 0;
    for (int trial = 0; trial < 300; ++trial)
    {
        auto b = good;
        for (int k = 0; k < 1 + trial % 4; ++k)
            b[(trial % 3 == 0 ? next() % 1700 : next()) % b.size()] ^= (std::uint8_t) (1u << (next() % 8));
        PianoModel pm;
        pm.load (b.data(), b.size());
        stillValid += pm.isValid() ? 1 : 0;
        CHECK (probe (pm) || ! pm.isValid(), "trial %d probe", trial);
    }
    std::printf ("  300 random corruptions: %d still parse (data bytes), none crashed\n", stillValid);
    PianoModel none;
    none.load (nullptr, 0);
    CHECK (! none.isValid() && probe (none), "null blob");
}

void testPianoModelHelpers()
{
    std::printf ("PianoModel zones and layers\n");
    const auto& pm = PianoModel::instance();
    if (! pm.isValid()) { CHECK (false, "model invalid"); return; }

    // zones: every anchor serves itself and +-1 semitone; the middle of two anchors goes to the nearer one.
    for (int a = 0; a < pm.numAnchors(); ++a)
    {
        const int key = pm.anchorKey (a);
        int d = 99;
        CHECK (pm.nearestAnchor (key, d) == a && d == 0, "anchor %d itself", key);
        CHECK (pm.nearestAnchor (key + 1, d) == a && d == 1, "key %d -> anchor %d, d=%d", key + 1, key, d);
        CHECK (pm.nearestAnchor (key - 1, d) == a && d == -1, "key %d -> anchor %d, d=%d", key - 1, key, d);
        if (a + 1 < pm.numAnchors())
        {
            const int gap = pm.anchorKey (a + 1) - key;
            if (gap == 3)
                CHECK (pm.nearestAnchor (key + 2, d) == a + 1 && d == -1, "key %d -> next anchor", key + 2);
            if (gap % 2 == 0)   // a tie goes to the lower anchor
                CHECK (pm.nearestAnchor (key + gap / 2, d) == a && d == gap / 2, "tie at %d", key + gap / 2);
        }
    }
    int d = 0;
    CHECK (pm.nearestAnchor (0, d) == 0 && d == -pm.anchorKey (0), "below the lowest anchor");
    CHECK (pm.nearestAnchor (127, d) == pm.numAnchors() - 1 && d == 127 - pm.anchorKey (pm.numAnchors() - 1), "above the highest");
    CHECK (std::abs (PianoModel::transposeRatio (12) - 2.0f) < 1e-6f && std::abs (PianoModel::transposeRatio (-1) - 0.943874f) < 1e-5f, "transposition ratio");

    // layer centres: the gate's integer layer velocities
    const int expect[16] = { 14, 30, 36, 40, 45, 48, 54, 60, 68, 76, 84, 92, 100, 108, 116, 124 };
    for (int l = 0; l < 16; ++l)
        CHECK (pm.layerCentre (l) == expect[l], "centre %d = %d", l, pm.layerCentre (l));

    auto b = pm.layerBlend (60.0f);                       // exactly a centre
    CHECK (b.count == 1 && b.layer[0] == 7 && b.scale == 1.0f, "centre 60");
    b = pm.layerBlend (64.0f);                            // between 60 (layer 7) and 68 (layer 8): half way
    CHECK (b.count == 2 && b.layer[0] == 7 && b.layer[1] == 8 && std::abs (b.weight[0] - 0.5f) < 1e-6f && std::abs (b.weight[1] - 0.5f) < 1e-6f, "v 64");
    b = pm.layerBlend (31.0f);                            // 30 -> 36: a = 1/6
    CHECK (b.count == 2 && b.layer[0] == 1 && b.layer[1] == 2 && std::abs (b.weight[1] - 1.0f / 6.0f) < 1e-6f, "v 31");
    b = pm.layerBlend (7.0f);                             // below layer 1: the SFZ's gain (amp_veltrack 73 %) re V 14
    {
        auto sfz = [] (double v) { return 1.0 + 0.73 * ((v / 127.0) * (v / 127.0) - 1.0); };
        const double want = sfz (7.0) / sfz (14.0);
        CHECK (b.count == 1 && b.layer[0] == 0 && std::abs (b.scale - want) < 1e-6, "v 7 scale %f (SFZ %f)", b.scale, want);
    }
    b = pm.layerBlend (127.0f);
    CHECK (b.count == 1 && b.layer[0] == 15 && b.scale == 1.0f, "v 127");
    b = pm.layerBlend (124.0f);
    CHECK (b.count == 1 && b.layer[0] == 15, "v 124");

    // blending: at a centre the layer's own value; between, log-magnitude linear (the dB mean at the middle)
    int a = pm.nearestAnchor (60, d);
    double worst = 0;
    for (int m = 0; m < pm.modeCount (a); m += 3)
    {
        const auto c = pm.amplitudeAt (a, m, pm.layerBlend (60.0f), 0);
        const auto own = pm.amplitude (a, m, 7, 0);
        worst = std::max (worst, (double) std::abs (c - own));
        const auto lo = pm.amplitude (a, m, 7, 1), hi = pm.amplitude (a, m, 8, 1);
        const auto mid = pm.amplitudeAt (a, m, pm.layerBlend (64.0f), 1);
        if (std::abs (lo) > 0 && std::abs (hi) > 0)
        {
            const double expectDb = 0.5 * (20 * std::log10 (std::abs (lo)) + 20 * std::log10 (std::abs (hi)));
            CHECK (std::abs (20 * std::log10 (std::abs (mid)) - expectDb) < 1e-3, "mode %d log-magnitude blend", m);
        }
    }
    CHECK (worst == 0.0, "a centre returns the layer's own fit (diff %g)", worst);
    const float on = pm.onsetAt (a, pm.layerBlend (64.0f));
    CHECK (std::abs (on - 0.5f * (pm.onset (a, 7) + pm.onset (a, 8))) < 1e-9f, "onset blend");

    // B20, the crossfade: a centre, below layer 1 and above layer 16 play one part at the velocity itself; between
    // two centres both layers at their centres, weights 1 - w_b and w_b per third-octave band (round 3: from the
    // layers' coherent band powers, XFAD, along the arc of the band's power curve; the sound starts at the
    // position t = a^2 / ((1 - a)^2 + a^2) between the parts' onsets).
    CHECK (PianoModel::crossfadeBand (31.25) == 0 && PianoModel::crossfadeBand (10.0) == 0
           && PianoModel::crossfadeBand (62.5 * 1.0001) == 3 && PianoModel::crossfadeBand (62.5 * 0.9999) == 2
           && PianoModel::crossfadeBand (1000.0) == 15 && PianoModel::crossfadeBand (20000.0) == PianoModel::kCrossfadeBands - 1,
           "crossfade bands: third octaves from 31.25 Hz");
    CHECK (PianoModel::crossfadePosition (0.0) == 0.0 && PianoModel::crossfadePosition (1.0) == 1.0
           && PianoModel::crossfadePosition (0.5) == 0.5 && std::abs (PianoModel::crossfadePosition (0.25) - 0.1) < 1e-15,
           "crossfade position a^2 / ((1 - a)^2 + a^2)");
    for (const float v : { 60.0f, 7.0f, 127.0f })
    {
        const auto x = pm.crossfade (a, v);
        bool ones = true;
        for (int k = 0; k < PianoModel::kCrossfadeBands; ++k)
            ones = ones && x.weight[0][k] == 1.0f;
        CHECK (x.count == 1 && x.velocity[0] == v && ones && x.layer[0] == pm.layerBlend (v).layer[0],
               "crossfade at V %.0f: one part", (double) v);
    }
    CHECK (pm.hasCrossfadeGrams(), "the blob holds the crossfade's band Grams (XFAD)");
    {
        const auto x = pm.crossfade (a, 64.0f);
        CHECK (x.count == 2 && x.layer[0] == 7 && x.layer[1] == 8 && x.velocity[0] == 60.0f && x.velocity[1] == 68.0f
               && x.position == 0.5, "crossfade at V 64: layers 8 and 9 at 60 and 68, starting half way between their onsets");
        // the weights: the arc weight of the Grams interpolated at t = 0.5, kappa = 0.5 dB x the centres' 8
        double worst = 0.0, worstSum = 0.0;
        for (int k = 0; k < PianoModel::kCrossfadeBands; ++k)
        {
            double a0, b0, c0, a1, b1, c1;
            pm.crossfadeGram (a, 7, 0, k, a0, b0, c0);
            pm.crossfadeGram (a, 7, 1, k, a1, b1, c1);
            const double w = PianoModel::crossfadeArcWeight (0.5 * (a0 + a1), 0.5 * (b0 + b1), 0.5 * (c0 + c1), 0.5,
                                                             PianoModel::kCrossfadeKappa * 8.0);
            worst = std::max (worst, std::abs ((double) x.weight[1][k] - w));
            worstSum = std::max (worstSum, std::abs ((double) x.weight[0][k] + (double) x.weight[1][k] - 1.0));
        }
        CHECK (worst < 1e-6 && worstSum < 1e-6, "crossfade at V 64: the bands' arc weights (worst %g, sum %g)", worst, worstSum);
    }
    {
        // The arc weight: a, 0 and 1 at the ends, monotone; on a coherent pair (P(w) = ((1 - w) A + w B)^2) without
        // the w term the band moves in equal dB steps; a silent side gives a.
        const double gaa = 1.0e-4, gbb = 4.0e-3, gab = std::sqrt (gaa * gbb);
        double worstDb = 0.0, prev = -1.0;
        bool monotone = true;
        for (int i = 0; i <= 16; ++i)
        {
            const double pos = i / 16.0, w = PianoModel::crossfadeArcWeight (gaa, gbb, gab, pos, 0.0);
            const double p = (1 - w) * (1 - w) * gaa + w * w * gbb + 2 * w * (1 - w) * gab;
            worstDb = std::max (worstDb, std::abs (10 * std::log10 (p) - ((1 - pos) * 10 * std::log10 (gaa) + pos * 10 * std::log10 (gbb))));
            const double wd = PianoModel::crossfadeArcWeight (gaa, gbb, -0.9 * gab, pos, 4.0);   // a dip between
            monotone = monotone && wd >= prev;
            prev = wd;
        }
        CHECK (worstDb < 0.05, "arc weight: a coherent pair moves in equal dB steps (worst %f dB)", worstDb);
        CHECK (monotone && PianoModel::crossfadeArcWeight (gaa, gbb, -0.9 * gab, 0.0, 4.0) == 0.0
               && PianoModel::crossfadeArcWeight (gaa, gbb, -0.9 * gab, 1.0, 4.0) == 1.0, "arc weight: monotone across a dip, 0 and 1 at the ends");
        CHECK (PianoModel::crossfadeArcWeight (0.0, gbb, 0.0, 0.3, 4.0) == 0.3, "arc weight: a silent side gives a");
    }
    // The Grams: every anchor and pair has power in some band, every correlation within [-1, 1], and layer 16
    // holds more than layer 1.
    int badGrams = 0, falls = 0;
    for (int k = 0; k < pm.numAnchors(); ++k)
    {
        double e0 = 0.0, e15 = 0.0;
        for (int j = 0; j + 1 < PianoModel::kLayers; ++j)
            for (int w = 0; w < 2; ++w)
            {
                double top = 0.0;
                for (int b = 0; b < PianoModel::kCrossfadeBands; ++b)
                {
                    double ga, gb, gx;
                    if (! pm.crossfadeGram (k, j, w, b, ga, gb, gx) || std::abs (gx) > std::sqrt (ga * gb) * (1.0 + 1e-9))
                        ++badGrams;
                    top = std::max (top, std::min (ga, gb));
                    if (j == 0 && w == 0) e0 += ga;
                    if (j == PianoModel::kLayers - 2 && w == 1) e15 += gb;
                }
                if (! (top > 0.0))
                    ++badGrams;
            }
        if (! (e15 > e0 && e0 > 0.0))
            ++falls;
    }
    CHECK (badGrams == 0, "crossfade Grams present and consistent (%d not)", badGrams);
    CHECK (falls == 0, "layer 16 holds more power than layer 1 at every anchor (%d not)", falls);
    int badBands = 0;
    for (int p = 0; p < pm.bodyPoles(); ++p)
        if (pm.bodyCrossfadeBand (p) != PianoModel::crossfadeBand ((double) pm.bodyFreq (p)))
            ++badBands;
    CHECK (badBands == 0, "every class G pole's crossfade band is its frequency's (%d not)", badBands);
    // The strike modes that stay with the body on a transposed key: those on a class G pole's frequency.
    int companions = 0, total = 0;
    for (int k = 0; k < pm.numAnchors(); ++k)
        for (int i = 0; i < pm.strikeModeCount (k); ++i, ++total)
            if (pm.strikeFollowsBody (k, i))
            {
                ++companions;
                bool found = false;
                for (int p = 0; p < pm.bodyPoles() && ! found; ++p)
                    found = std::abs ((double) pm.bodyFreq (p) - (double) pm.strikeFreq (k, i)) <= 1.0e-6 * (double) pm.strikeFreq (k, i);
                CHECK (found, "anchor %d strike mode %d: a G companion on a pole", pm.anchorKey (k), i);
            }
    std::printf ("  %d of %d strike modes are class G companions\n", companions, total);
    CHECK (companions > 0 && companions < total, "some strike modes are G companions, most are not");
}

bool gStrictCpu = false;   // `PetrichorTests cpu`: testPerformance's strict wall-clock gate (B14)

void testPerformance()
{
    std::printf ("Performance\n");
    // 64 sustained voices, wind, rain, rumble, 10 s at 44.1 kHz. The default suite gates loosely (a machine that
    // is shared makes a wall-clock limit flaky, commit 790e7f5); `PetrichorTests cpu` takes the best of 5 runs and
    // requires >= 1.3x real time (7.5 s CPU). Run it pinned to an idle core: taskset -c 3 PetrichorTests cpu.
    const int runs = gStrictCpu ? 5 : 1;
    double best = 1.0e9;
    for (int run = 0; run < runs; ++run)
    {
        PetrichorEngine e;
        e.prepare (kFs, 512);
        EngineParams p;
        p.sustain = 3.0f;
        e.setParams (p);
        e.setSustainPedal (true);
        std::vector<float> l, r;
        int key = 21;
        const auto t0 = std::chrono::steady_clock::now();
        render (e, 10.0, l, r, [&] (size_t pos) {
            if (pos % 1536 == 0) { e.noteOn (key, 100); key = key >= 108 ? 21 : key + 1; }
        });
        const double secs = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        best = std::min (best, secs);
        std::printf ("  10 s with 64 sustained voices, wind, rain, rumble: %.2f s CPU (%.1fx realtime)\n", secs, 10.0 / secs);
    }
    CHECK (best < 10.0, "must run faster than real time");
    if (gStrictCpu)
    {
        std::printf ("  best of %d: %.2f s (%.2fx realtime)\n", runs, best, 10.0 / best);
        CHECK (best <= 7.5, "64 voices with all weather at >= 1.3x real time (best of 5 <= 7.5 s)");
    }
}

} // namespace

int main (int argc, char** argv)
{
    // `PetrichorTests <substring>` runs only the tests whose name contains it (case-insensitive): `host` runs H1's.
    std::string filter = argc > 1 ? argv[1] : "";
    std::transform (filter.begin(), filter.end(), filter.begin(), [] (unsigned char c) { return (char) std::tolower (c); });
    auto run = [&filter] (std::string name, void (*test)())
    {
        std::transform (name.begin(), name.end(), name.begin(), [] (unsigned char c) { return (char) std::tolower (c); });
        if (name.find (filter) != std::string::npos || (filter == "cpu" && name == "testperformance"))
            test();
    };
    gStrictCpu = filter == "cpu";
    hosttests::setStrictTiming (filter == "cpu");   // `PetrichorTests cpu`: the strict wall-clock spike check
#define RUN(test) run (#test, test)
    RUN (testMarshallPalmer);
    RUN (testTerminalVelocity);
    RUN (testStrouhal);
    RUN (testAbsorption);
    RUN (testKolmogorovSpectrum);
    RUN (testPitchAndInharmonicity);
    RUN (testVelocityIsDistance);
    RUN (testAbsorptionOnClasses);
    RUN (testThunderIsOnlyTheStrike);
    RUN (testThunderRumbleModulates);
    RUN (testPianoIIsSynthesised);
    RUN (testPianoBody);
    RUN (testPianoVelocityContinuity);
    RUN (testRelease);
    RUN (testReleaseResonance);
    RUN (testStrouhalLfoRate);
    RUN (testRainCoupling);
    RUN (testThunderIsTheHammer);
    RUN (testWindFuse);
    RUN (testRainOverlayAndFuse);
    RUN (testStormFollow);
    RUN (testPianoCharacter);
    RUN (testPianoIILevel);
    RUN (testPianoModelRoundTrip);
    RUN (testPianoModelCorrupt);
    RUN (testPianoModelHelpers);
    RUN (testStabilityAndSilence);
    RUN (testPerformance);
    RUN (hosttests::testHostBlockSizes);
    RUN (hosttests::testHostParamJumps);
    RUN (hosttests::testHostDenormals);
    RUN (hosttests::testHostMidi);
    RUN (hosttests::testHostPrepareReset);
    RUN (hosttests::testHostCpuSpikes);
    RUN (hosttests::testHostStandIns);
#undef RUN
    checks += hosttests::checks();
    failures += hosttests::failures();

    std::printf ("\n%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
