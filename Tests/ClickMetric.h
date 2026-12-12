#pragma once

// The click metric of plans/host-robustness.md H1 item 3 (testHostParamJumps), shared by the engine's host tests
// (Tests/HostTests.cpp) and the plug-in's automation test (Tests/PluginTests.cpp, H2 item 4). No JUCE, no engine.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace clickmetric
{

/** 1 ms frames (from sample `from`, `count` frames) of the RMS of the first difference x[n] - x[n-1]. */
inline std::vector<double> clickFrames (const std::vector<float>& x, double fs, size_t from, size_t count)
{
    const size_t frame = (size_t) std::lround (fs / 1000.0);
    std::vector<double> rms (count, 0.0);
    for (size_t f = 0; f < count; ++f)
    {
        double sum = 0.0;
        for (size_t i = from + f * frame; i < from + (f + 1) * frame && i < x.size(); ++i)
        {
            const double d = i > 0 ? (double) x[i] - (double) x[i - 1] : (double) x[i];
            sum += d * d;
        }
        rms[f] = std::sqrt (sum / (double) frame);
    }
    return rms;
}

/** Largest |x[n] - x[n-1]| over [from, to). */
inline double maxStep (const std::vector<float>& x, size_t from, size_t to)
{
    double m = 0.0;
    for (size_t i = std::max<size_t> (from, 1); i < std::min (to, x.size()); ++i)
        m = std::max (m, std::abs ((double) x[i] - (double) x[i - 1]));
    return m;
}

/** The click criterion of plans/host-robustness.md H1 item 3 for one channel of a jump render C against the constant
    renders A (old value) and B (new value), over the frames [w0, w0 + frames) (1 ms each):
      frames: C's click frame <= max(A, B) + 6 dB;  steps: max |C[n] - C[n-1]| <= 2 x the largest of A's and B's.
    `literal` compares frame by frame, as the plan words it. The enforced form compares against A's and B's envelope:
    the largest of their frames within +-`spread` frames (one period of the chord's lowest string), and at least the
    weather's own level `weatherFrame` / `weatherStep` (the largest frame / step of the weather-alone renders with
    these values over their steady part: 0.66 s beside the chord, 7.5 s for the weather alone, whose rain has a heavy
    tail of rare large drops near the listener, about one every 2-4 s). After a jump C is a different realisation of
    the stochastic weather (rain grains, wind noise: their draws follow the parameters) and its strings sit at other
    phases (wind pitch), so a frame-by-frame comparison measures phase and chance, not clicks; a click still has to
    clear the envelope. */
struct ClickResult
{
    bool literal = true, enforced = true;
    double frameMargin = -400.0, stepRatio = 0.0;   // enforced: worst frame over its line (dB), worst step / line
    char detail[200] = "";
};

inline void judgeClicks (const std::vector<float>& c, const std::vector<float>& a, const std::vector<float>& b, double fs,
                         size_t w0, size_t frames, size_t spread, double weatherFrame, double weatherStep, ClickResult& out)
{
    const size_t frame = (size_t) std::lround (fs / 1000.0);
    const size_t e0 = w0 - spread * frame, eFrames = frames + 2 * spread;
    const auto fc = clickFrames (c, fs, w0, frames), fa = clickFrames (a, fs, e0, eFrames), fb = clickFrames (b, fs, e0, eFrames);
    constexpr double floorRms = 1.0e-7;   // -140 dB: digital silence in both references
    for (size_t f = 0; f < frames; ++f)
    {
        const double here = std::max ({ fa[f + spread], fb[f + spread], floorRms });
        double envelope = std::max (here, weatherFrame);
        for (size_t g = f; g <= f + 2 * spread; ++g)
            envelope = std::max ({ envelope, fa[g], fb[g] });
        if (fc[f] > 2.0 * here)
            out.literal = false;
        const double margin = 20.0 * std::log10 (std::max (fc[f], 1.0e-12) / (2.0 * envelope));
        out.frameMargin = std::max (out.frameMargin, margin);
        if (margin > 0.0 && out.enforced)
        {
            out.enforced = false;
            std::snprintf (out.detail, sizeof out.detail, "frame %+.0f ms: %.3g > 2 x %.3g (A %.3g, B %.3g here)",
                           (double) f - 2.0, fc[f], envelope, fa[f + spread], fb[f + spread]);
        }
    }
    const double sc = maxStep (c, w0, w0 + frames * frame);
    const double sab = std::max ({ maxStep (a, w0, w0 + frames * frame), maxStep (b, w0, w0 + frames * frame), floorRms });
    if (sc > 2.0 * sab)
        out.literal = false;
    const double ratio = sc / (2.0 * std::max (sab, weatherStep));
    out.stepRatio = std::max (out.stepRatio, ratio);
    if (ratio > 1.0 && out.enforced)
    {
        out.enforced = false;
        std::snprintf (out.detail, sizeof out.detail, "step %.3g > 2 x %.3g", sc, std::max (sab, weatherStep));
    }
}

/** A splice step this many times A's and B's largest within +-spread ms of the jump is a real discontinuity (H1). */
constexpr double kRealStep = 4.0;

/** The negative control of H1: the hard splice an unsmoothed jump would make, A up to sample j and B from it. `real`
    when its step at j exceeds kRealStep x the largest step of A and B within +-spread ms; `flagged` when judgeClicks
    rejects the splice. A real splice must be flagged. */
struct SpliceResult
{
    bool real = false, flagged = false;
    double ratio = 0.0;
};

inline void judgeSplice (const std::vector<float>& a, const std::vector<float>& b, size_t j, size_t total, double fs,
                         size_t w0, size_t frames, size_t spread, double weatherFrame, double weatherStep, SpliceResult& out)
{
    const size_t frame = (size_t) std::lround (fs / 1000.0);
    std::vector<float> splice (a.begin(), a.begin() + (std::ptrdiff_t) j);
    splice.insert (splice.end(), b.begin() + (std::ptrdiff_t) j, b.begin() + (std::ptrdiff_t) total);
    const size_t n0 = j - spread * frame, n1 = j + spread * frame;
    const double local = std::max ({ maxStep (a, n0, n1), maxStep (b, n0, n1), 1.0e-7 });
    const double jumpStep = std::abs ((double) splice[j] - (double) splice[j - 1]);
    out.ratio = std::max (out.ratio, jumpStep / local);
    out.real = out.real || jumpStep > kRealStep * local;
    ClickResult cr;
    judgeClicks (splice, a, b, fs, w0, frames, spread, weatherFrame, weatherStep, cr);
    out.flagged = out.flagged || ! cr.enforced;
}

} // namespace clickmetric
