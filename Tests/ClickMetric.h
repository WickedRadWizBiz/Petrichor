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

/** The largest |x[n] - x[n-1]| of each of `count` 1 ms frames from sample `from`. */
inline std::vector<double> stepFrames (const std::vector<float>& x, double fs, size_t from, size_t count)
{
    const size_t frame = (size_t) std::lround (fs / 1000.0);
    std::vector<double> m (count, 0.0);
    for (size_t f = 0; f < count; ++f)
        for (size_t i = from + f * frame; i < from + (f + 1) * frame && i < x.size(); ++i)
            m[f] = std::max (m[f], std::abs (i > 0 ? (double) x[i] - (double) x[i - 1] : (double) x[i]));
    return m;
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
      frames: C's click frame <= max(A, B) + 6 dB;  steps: |C[n] - C[n-1]| <= 2 x the largest of A's and B's.
    Both lines are local (H1d): the step line of each 1 ms frame is the largest step of A and B within +-`spread` frames
    of it (inside the window), not one line for the whole window.
    `literal` compares frame by frame, as the plan words it. The enforced form compares against A's and B's envelope:
    the largest of their frames within +-`spread` frames (one period of the chord's lowest string), and at least the
    weather's own level `weatherFrame` / `weatherStep` (the largest frame / step of the weather-alone renders with
    these values over their steady part: 0.66 s beside the chord, 7.5 s for the weather alone, whose rain has a heavy
    tail of rare large drops near the listener, about one every 2-4 s). After a jump C is a different realisation of
    the stochastic weather (rain grains, wind noise: their draws follow the parameters) and its strings sit at other
    phases (wind pitch), so a frame-by-frame comparison measures phase and chance, not clicks; a click still has to
    clear the envelope. The step line was once the largest step of A and B over the whole window; a gust of the
    maximum wind 20-100 ms after the jump then hid a hard splice at the jump (H1d, plans/h1d.md), so it is local. */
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
    // Steps: the line is local, as the frames' envelope is. A step in frame f of C is compared with the largest step of A
    // and B within +-`spread` frames of it (inside the window: so never above the line of one window-wide maximum), and
    // at least the weather's own largest step. A window-wide line let a gust of the maximum wind 20-100 ms after the
    // jump hide a hard splice (H1d: wind_speed at 1.024 s, step 4.5 x the largest within +-8 ms against a line of 2 x
    // 0.020).
    const auto sc = stepFrames (c, fs, w0, frames), sa = stepFrames (a, fs, w0, frames), sb = stepFrames (b, fs, w0, frames);
    const double scAll = *std::max_element (sc.begin(), sc.end());
    const double sabAll = std::max ({ *std::max_element (sa.begin(), sa.end()), *std::max_element (sb.begin(), sb.end()), floorRms });
    if (scAll > 2.0 * sabAll)
        out.literal = false;
    for (size_t f = 0; f < frames; ++f)
    {
        double local = floorRms;
        for (size_t g = f > spread ? f - spread : 0; g <= std::min (f + spread, frames - 1); ++g)
            local = std::max ({ local, sa[g], sb[g] });
        const double line = 2.0 * std::max (local, weatherStep);
        const double ratio = sc[f] / line;
        out.stepRatio = std::max (out.stepRatio, ratio);
        if (ratio > 1.0 && out.enforced)
        {
            out.enforced = false;
            std::snprintf (out.detail, sizeof out.detail, "step %.3g in frame %+.0f ms > 2 x %.3g", sc[f], (double) f - 2.0,
                           std::max (local, weatherStep));
        }
    }
}

/** A splice step this many times A's and B's largest within +-spread ms of the jump is a real discontinuity (H1). */
constexpr double kRealStep = 4.0;

/** The negative control of H1: the hard splice an unsmoothed jump would make, A up to sample j and B from it. `real`
    when its step at j exceeds kRealStep x the largest step of A and B within +-spread ms on some channel; `flagged`
    when judgeClicks rejects the splice on some channel. A real splice must be flagged, except where `hidden`: every real
    channel's step is within twice `weatherStep`, the largest step the weather alone makes over its span (the line's
    floor, which keeps the rare big rain drops and gusts of a different realisation from reading as clicks), so the
    splice is no larger than what the weather does on its own and cannot be told from it by any step line. */
struct SpliceResult
{
    bool real = false, flagged = false, hidden = true;
    double ratio = 0.0, jumpStep = 0.0, local = 0.0;   // the worst channel's ratio, with its splice step and local largest step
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
    if (jumpStep / local > out.ratio) { out.ratio = jumpStep / local; out.jumpStep = jumpStep; out.local = local; }
    if (jumpStep > kRealStep * local)
    {
        out.real = true;
        out.hidden = out.hidden && jumpStep <= 2.0 * weatherStep;
    }
    ClickResult cr;
    judgeClicks (splice, a, b, fs, w0, frames, spread, weatherFrame, weatherStep, cr);
    out.flagged = out.flagged || ! cr.enforced;
}

} // namespace clickmetric
