// Host-robustness tests (plans/host-robustness.md, stage H1): the engine driven as a plug-in host drives it.
// renderHost() splits each host block at its events exactly as PetrichorAudioProcessor::processBlock does
// (parameters read once per host block, at its start; process() up to each MIDI event, the event, the rest).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#define PETRICHOR_SPECS_ONLY
#include "../Source/Plugin/Parameters.h"
#include "HostTests.h"

using namespace petrichor;

namespace hosttests
{
namespace
{
int nFailures = 0, nChecks = 0;

#define HCHECK(cond, ...)                                                   \
    do {                                                                    \
        ++nChecks;                                                          \
        if (! (cond)) {                                                     \
            ++nFailures;                                                    \
            std::printf ("  FAIL %s:%d  %s  -- ", __FILE__, __LINE__, #cond); \
            std::printf (__VA_ARGS__);                                      \
            std::printf ("\n");                                             \
        }                                                                   \
    } while (0)

//==============================================================================
// Harness

/** A host-side event. MIDI-like events land on their sample; a parameter change is read by the host at the start
    of the first host block that begins at or after its sample (as an APVTS value read once per processBlock). */
struct HostEvent
{
    enum Kind { NoteOn, NoteOff, Pedal, Params };
    int64_t sample = 0;
    Kind kind = NoteOn;
    int key = 0, velocity = 0;
    bool down = false;
    EngineParams params {};
};

/** Host block sizes, used in turn (and repeated). */
using BlockPattern = std::vector<int>;

/** A seeded pattern of host block sizes between 1 and 4096. */
BlockPattern randomPattern (uint32_t seed, int count = 64)
{
    Rng rng (seed);
    BlockPattern p;
    for (int i = 0; i < count; ++i)
    {
        // Log-uniform, so small and large blocks both occur.
        const float u = rng.uniform();
        p.push_back (std::clamp ((int) std::lround (std::exp (u * std::log (4096.0f))), 1, 4096));
    }
    return p;
}

/** Renders `total` samples as a host does: blocks from `pattern`, setParams at each block start with the newest
    parameter event at or before it, each block split at its MIDI events (in their order). `events` sorted by sample.
    Returns the first sample of the block where each Params event took effect (in event order). */
std::vector<int64_t> renderHost (PetrichorEngine& e, const BlockPattern& pattern, const std::vector<HostEvent>& events,
                                 const EngineParams& initial, size_t total, std::vector<float>& left, std::vector<float>& right)
{
    left.assign (total, 0.0f);
    right.assign (total, 0.0f);
    std::vector<int64_t> applied;
    EngineParams current = initial;
    size_t nextParams = 0, nextMidi = 0, blockIndex = 0;
    int64_t pos = 0;
    while (pos < (int64_t) total)
    {
        const int64_t blockEnd = std::min<int64_t> ((int64_t) total, pos + pattern[blockIndex++ % pattern.size()]);

        // The host reads its parameters once per block.
        for (; nextParams < events.size(); ++nextParams)
        {
            if (events[nextParams].kind != HostEvent::Params)
                continue;
            if (events[nextParams].sample > pos)
                break;
            current = events[nextParams].params;
            applied.push_back (pos);
        }
        e.setParams (current);

        // Split at each MIDI event inside the block (processBlock's renderUpTo + handleMidi).
        int64_t at = pos;
        for (; nextMidi < events.size(); ++nextMidi)
        {
            const auto& ev = events[nextMidi];
            if (ev.kind == HostEvent::Params)
                continue;
            if (ev.sample >= blockEnd)
                break;
            const int64_t to = std::max (at, ev.sample);
            if (to > at)
                e.process (left.data() + at, right.data() + at, (int) (to - at));
            at = to;
            switch (ev.kind)
            {
                case HostEvent::NoteOn:  e.noteOn (ev.key, ev.velocity); break;
                case HostEvent::NoteOff: e.noteOff (ev.key); break;
                case HostEvent::Pedal:   e.setSustainPedal (ev.down); break;
                case HostEvent::Params:  break;
            }
        }
        if (blockEnd > at)
            e.process (left.data() + at, right.data() + at, (int) (blockEnd - at));
        pos = blockEnd;
    }
    return applied;
}

/** Residual energy over reference energy (dB): 10 log10(sum (a - ref)^2 / sum ref^2). */
double nullDb (const std::vector<float>& a, const std::vector<float>& reference)
{
    double num = 0.0, den = 0.0;
    for (size_t i = 0; i < std::min (a.size(), reference.size()); ++i)
    {
        const double d = (double) a[i] - (double) reference[i];
        num += d * d;
        den += (double) reference[i] * reference[i];
    }
    if (num == 0.0)
        return -400.0;
    return 10.0 * std::log10 (num / std::max (den, 1.0e-300));
}

/** 1 ms frames (from sample `from`, `count` frames) of the RMS of the first difference x[n] - x[n-1]. */
std::vector<double> clickFrames (const std::vector<float>& x, double fs, size_t from, size_t count)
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
double maxStep (const std::vector<float>& x, size_t from, size_t to)
{
    double m = 0.0;
    for (size_t i = std::max<size_t> (from, 1); i < std::min (to, x.size()); ++i)
        m = std::max (m, std::abs ((double) x[i] - (double) x[i - 1]));
    return m;
}

int64_t at (double seconds48k, double fs) { return (int64_t) std::llround (seconds48k / 48000.0 * fs); }

/** Scene S: a Piano I chord (or Piano II at character 1) with pedal down / up, note-offs and weather at defaults,
    events at odd sample offsets (given at 48 kHz, scaled to fs). 2 s. */
std::vector<HostEvent> sceneS (double fs)
{
    std::vector<HostEvent> ev;
    auto on  = [&] (double s, int key, int vel) { HostEvent e; e.sample = at (s, fs); e.kind = HostEvent::NoteOn; e.key = key; e.velocity = vel; ev.push_back (e); };
    auto off = [&] (double s, int key)          { HostEvent e; e.sample = at (s, fs); e.kind = HostEvent::NoteOff; e.key = key; ev.push_back (e); };
    auto ped = [&] (double s, bool down)        { HostEvent e; e.sample = at (s, fs); e.kind = HostEvent::Pedal; e.down = down; ev.push_back (e); };
    on (1001, 48, 90);  on (1001, 55, 70);
    on (5003, 60, 100); on (5011, 64, 80);
    ped (20011, true);
    off (30013, 48);    off (30013, 55);
    on (40009, 72, 110);
    off (52021, 60);    off (52021, 64);   off (52027, 72);
    ped (60017, false);
    on (70001, 33, 60); on (70001, 33, 75);  // a re-strike on the same sample
    off (85003, 33);
    std::stable_sort (ev.begin(), ev.end(), [] (const HostEvent& a, const HostEvent& b) { return a.sample < b.sample; });
    return ev;
}

//==============================================================================
void runBlockSizes()
{
    std::printf ("Host block sizes (null against the 32-sample render, both channels)\n");
    const double rates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };
    std::vector<BlockPattern> patterns { { 1 }, { 7 }, { 31 }, { 32 }, { 33 }, { 513 }, { 4096 }, randomPattern (0xB10C5u) };
    const char* names[] = { "1", "7", "31", "32", "33", "513", "4096", "random" };

    for (float character : { 0.0f, 1.0f })
    {
        for (double fs : rates)
        {
            // Piano II at 48 kHz only (its paths are the same at every rate; the matrix is for Piano I).
            if (character > 0.0f && fs != 48000.0)
                continue;
            EngineParams p;      // weather at defaults
            p.character = character;
            const auto events = sceneS (fs);
            const size_t total = (size_t) std::llround (2.0 * fs);

            std::vector<float> refL, refR;
            {
                PetrichorEngine e;
                e.setParams (p);
                e.prepare (fs, 32);
                renderHost (e, { 32 }, events, p, total, refL, refR);
            }
            double peak = 0.0;
            for (size_t i = 0; i < total; ++i)
                peak = std::max ({ peak, (double) std::abs (refL[i]), (double) std::abs (refR[i]) });
            HCHECK (peak > 1.0e-3 && std::isfinite (peak), "scene must sound (peak %.3g)", peak);

            double worst = -400.0;
            std::string line;
            for (size_t k = 0; k < patterns.size(); ++k)
            {
                PetrichorEngine e;
                e.setParams (p);
                e.prepare (fs, *std::max_element (patterns[k].begin(), patterns[k].end()));
                std::vector<float> l, r;
                renderHost (e, patterns[k], events, p, total, l, r);
                const double nl = nullDb (l, refL), nr = nullDb (r, refR);
                worst = std::max ({ worst, nl, nr });
                char buf[64];
                std::snprintf (buf, sizeof buf, " %s:%.0f", names[k], std::max (nl, nr));
                line += buf;
                HCHECK (nl <= -90.0 && nr <= -90.0, "fs %.0f, character %.0f, blocks %s: null L %.1f dB, R %.1f dB (<= -90)",
                        fs, (double) character, names[k], nl, nr);
            }
            std::printf ("  %6.0f Hz, %s: worst %.1f dB |%s\n", fs, character > 0.0f ? "II" : "I ", worst, line.c_str());
        }
    }
}

//==============================================================================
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

void judgeClicks (const std::vector<float>& c, const std::vector<float>& a, const std::vector<float>& b, double fs,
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

void runParamJumps()
{
    std::printf ("Host parameter jumps (min <-> max at 1 s; click frames and steps against the constant renders)\n");
    constexpr double fs = 48000.0;

    // Settings made after prepare() but before the first sample do not glide: the same as made before prepare()
    // (the gains excepted: prepare() starts them at its own settings, PetrichorRender's `settled`).
    {
        EngineParams p;
        p.stereoWidth = 0.15f; p.tuningA4Hz = 431.0f; p.resonance = 0.9f; p.character = 0.3f; p.rainLevel = 0.7f;
        p.rainBlend = 0.8f; p.windBlend = 0.2f; p.turbulence = 0.9f;
        std::vector<float> l[2], r[2];
        for (int k = 0; k < 2; ++k)
        {
            PetrichorEngine e;
            if (k == 0)
                e.setParams (p);
            e.prepare (fs, 256);
            e.setParams (p);
            std::vector<HostEvent> ev;
            HostEvent pd; pd.sample = 0; pd.kind = HostEvent::Pedal; pd.down = true; ev.push_back (pd);
            for (int key : { 40, 52, 59, 64 })
            {
                HostEvent on; on.sample = 0; on.kind = HostEvent::NoteOn; on.key = key; on.velocity = 90; ev.push_back (on);
            }
            renderHost (e, { 256 }, ev, p, (size_t) (0.5 * fs), l[k], r[k]);
        }
        HCHECK (l[0] == l[1] && r[0] == r[1], "settings before the first sample must not glide (null %.1f / %.1f dB)",
                nullDb (l[1], l[0]), nullDb (r[1], r[0]));
    }

    const auto& specs = params::all();
    const size_t total = (size_t) (1.16 * fs);
    const int64_t jumpAt = (int64_t) fs;    // 1.0 s
    const size_t frame = (size_t) std::lround (fs / 1000.0);
    const size_t spread = 8;                 // +-8 ms: a period of C2 (65 Hz), the chord's lowest string
    const size_t steadyFrom = (size_t) (0.5 * fs);
    const size_t weatherTotal = (size_t) (8.0 * fs);   // the weather-alone renders (cheap: no strings)

    // Context 0: a held Piano I chord with the pedal down, weather on. Context 1: weather alone (rendered first: its
    // constant renders give the weather's own level for both contexts).
    auto contextEvents = [&] (int context)
    {
        std::vector<HostEvent> ev;
        if (context == 0)
        {
            HostEvent pd; pd.sample = 960; pd.kind = HostEvent::Pedal; pd.down = true; ev.push_back (pd);
            int i = 0;
            for (int key : { 36, 48, 55, 60, 64, 67, 76 })
            {
                HostEvent on; on.sample = 2400 + 37 * i++; on.kind = HostEvent::NoteOn; on.key = key; on.velocity = 96; ev.push_back (on);
            }
        }
        return ev;
    };

    int failed = 0, literalMisses = 0, cases = 0;
    int splicesReal = 0, splicesCaught = 0, splicesFlagged = 0;
    std::string realList;
    constexpr double kRealStep = 4.0;   // a splice step this many times A's and B's largest within +-8 ms is a click
    double worstFrameMargin = -400.0, worstStepRatio = 0.0;
    std::string worstFrameCase, worstStepCase;
    for (const auto& spec : specs)
    {
        for (int block : { 512, 1 })
        {
            // The weather's own level per channel: [0] over the chord renders' span, [1] over 7.5 s.
            double weatherFrame[2][2] = {}, weatherStep[2][2] = {};
            for (int context : { 1, 0 })
            {
                const float values[2] = { spec.min, spec.max };
                std::vector<float> constL[2], constR[2];
                const auto base = contextEvents (context);
                auto paramsWith = [&] (float v) { EngineParams p; p.*(spec.field) = v; return p; };
                for (int v = 0; v < 2; ++v)
                {
                    PetrichorEngine e;
                    e.setParams (paramsWith (values[v]));
                    e.prepare (fs, block);
                    renderHost (e, { block }, base, paramsWith (values[v]), context == 1 ? weatherTotal : total, constL[v], constR[v]);
                    if (context == 1)
                    {
                        for (int ch = 0; ch < 2; ++ch)
                        {
                            const auto& x = ch == 0 ? constL[v] : constR[v];
                            for (int span = 0; span < 2; ++span)
                            {
                                const size_t end = span == 0 ? total : weatherTotal;
                                const auto fx = clickFrames (x, fs, steadyFrom, (end - steadyFrom) / frame);
                                weatherFrame[span][ch] = std::max (weatherFrame[span][ch], *std::max_element (fx.begin(), fx.end()));
                                weatherStep[span][ch] = std::max (weatherStep[span][ch], maxStep (x, steadyFrom, end));
                            }
                        }
                    }
                }
                for (int dir = 0; dir < 2; ++dir)
                {
                    const int from = dir, to = 1 - dir;
                    auto ev = base;
                    HostEvent jump; jump.sample = jumpAt; jump.kind = HostEvent::Params; jump.params = paramsWith (values[to]);
                    ev.push_back (jump);
                    std::stable_sort (ev.begin(), ev.end(), [] (const HostEvent& a, const HostEvent& b) { return a.sample < b.sample; });

                    PetrichorEngine e;
                    e.setParams (paramsWith (values[from]));
                    e.prepare (fs, block);
                    std::vector<float> l, r;
                    const auto applied = renderHost (e, { block }, ev, paramsWith (values[from]), total, l, r);
                    const int64_t j = applied.empty() ? jumpAt : applied.front();
                    const size_t w0 = (size_t) (j - (int64_t) (2 * frame));
                    const size_t frames = 102;   // [jump - 2 ms, jump + 100 ms]

                    ClickResult res;
                    char detail[256] = "";
                    for (int ch = 0; ch < 2; ++ch)
                    {
                        ClickResult cr;
                        judgeClicks (ch == 0 ? l : r, ch == 0 ? constL[from] : constR[from], ch == 0 ? constL[to] : constR[to],
                                     fs, w0, frames, spread, weatherFrame[context][ch], weatherStep[context][ch], cr);
                        res.literal = res.literal && cr.literal;
                        if (! cr.enforced && res.enforced)
                            std::snprintf (detail, sizeof detail, "ch %d %s", ch, cr.detail);
                        res.enforced = res.enforced && cr.enforced;
                        res.frameMargin = std::max (res.frameMargin, cr.frameMargin);
                        res.stepRatio = std::max (res.stepRatio, cr.stepRatio);
                    }
                    const std::string name = std::string (spec.id) + (context == 0 ? " chord" : " weather")
                                           + (block == 1 ? " b1" : " b512") + (dir == 0 ? " up" : " down");
                    if (res.frameMargin > worstFrameMargin) { worstFrameMargin = res.frameMargin; worstFrameCase = name; }
                    if (res.stepRatio > worstStepRatio)     { worstStepRatio = res.stepRatio; worstStepCase = name; }
                    ++cases;
                    failed += res.enforced ? 0 : 1;
                    literalMisses += res.literal ? 0 : 1;
                    HCHECK (res.enforced, "%s %s -> %s (%s, block %d): %s", spec.id, dir == 0 ? "min" : "max", dir == 0 ? "max" : "min",
                            context == 0 ? "held chord + pedal + weather" : "weather alone", block, detail);

                    // Negative control: the hard splice an unsmoothed jump would make, A up to the jump sample and B
                    // from it. Where its step at the splice is a real discontinuity (> kRealStep x the largest step
                    // of A and B within +-spread ms of it, on either channel), the criterion must flag it.
                    {
                        bool real = false, flagged = false;
                        double ratio = 0.0;
                        for (int ch = 0; ch < 2; ++ch)
                        {
                            const auto& a = ch == 0 ? constL[from] : constR[from];
                            const auto& b = ch == 0 ? constL[to] : constR[to];
                            std::vector<float> splice (a.begin(), a.begin() + j);
                            splice.insert (splice.end(), b.begin() + j, b.begin() + (int64_t) total);
                            const size_t n0 = (size_t) j - spread * frame, n1 = (size_t) j + spread * frame;
                            const double local = std::max ({ maxStep (a, n0, n1), maxStep (b, n0, n1), 1.0e-7 });
                            const double jumpStep = std::abs ((double) splice[(size_t) j] - (double) splice[(size_t) j - 1]);
                            ratio = std::max (ratio, jumpStep / local);
                            real = real || jumpStep > kRealStep * local;
                            ClickResult cr;
                            judgeClicks (splice, a, b, fs, w0, frames, spread, weatherFrame[context][ch], weatherStep[context][ch], cr);
                            flagged = flagged || ! cr.enforced;
                        }
                        splicesReal += real ? 1 : 0;
                        if (real)
                        {
                            char buf[96];
                            std::snprintf (buf, sizeof buf, "%s%s %.0fx", realList.empty() ? "" : ", ", name.c_str(), ratio);
                            realList += buf;
                        }
                        splicesCaught += (real && flagged) ? 1 : 0;
                        splicesFlagged += flagged ? 1 : 0;
                        if (real && ! flagged)
                            std::printf ("  splice not flagged: %s (step %.1f x the local largest)\n", name.c_str(), ratio);
                        HCHECK (! real || flagged, "negative control: the hard splice of %s (step %.1f x local) must be flagged",
                                name.c_str(), ratio);
                    }
                }
            }
        }
    }
    std::printf ("  %d jumps, %d click; worst frame %+.1f dB against its line (%s), worst step %.2f of its line (%s)\n",
                 cases, failed, worstFrameMargin, worstFrameCase.c_str(), worstStepRatio, worstStepCase.c_str());
    std::printf ("  (frame by frame, without the +-%zu ms envelope and the weather's level: %d of %d over the line)\n",
                 spread, literalMisses, cases);
    std::printf ("  negative control (hard splices A | B at the jump): %d with a real discontinuity (step > %.0f x local), "
                 "%d of them flagged; %d of %d splices flagged in all\n", splicesReal, kRealStep, splicesCaught, splicesFlagged, cases);
    std::printf ("  real discontinuities: %s\n", realList.c_str());
    HCHECK (splicesReal > 0 && splicesCaught == splicesReal, "every real splice must be flagged (%d of %d)", splicesCaught, splicesReal);
}

} // namespace

void testHostBlockSizes() { runBlockSizes(); }
void testHostParamJumps() { runParamJumps(); }
int checks()   { return nChecks; }
int failures() { return nFailures; }

} // namespace hosttests
