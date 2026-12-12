// Plug-in tests (plans/host-robustness.md, stage H2 items 1 to 3): PetrichorAudioProcessor and PetrichorAudioProcessorEditor
// driven the way a host drives them. A console app: on Linux run it under `xvfb-run -a` (the editor needs a display).
//
//   state     versioning, round trips, bad input        (item 1)
//   hygiene   reset, latency, tail, block sizes, mono   (item 2)
//   midi      MidiBuffers through the processor         (item 3)
//
// `PetrichorPluginTests <substr>` runs only the sections whose name contains the argument.

#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "Parameters.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <functional>
#include <memory>
#include <new>
#include <random>
#include <thread>

#ifndef PETRICHOR_FIXTURE_DIR
 #define PETRICHOR_FIXTURE_DIR "Tests/fixtures"
#endif

//==============================================================================
// Allocation counter: counts operator new on the calling thread only while armed (around processBlock).
namespace
{
thread_local bool tArmed = false;
std::atomic<long> gAllocations { 0 };

struct AllocationScope
{
    AllocationScope()  { gAllocations = 0; tArmed = true; }
    ~AllocationScope() { tArmed = false; }
    long count() const { return gAllocations.load(); }
};
} // namespace

void* operator new (std::size_t n)
{
    if (tArmed)
        ++gAllocations;
    if (void* p = std::malloc (n ? n : 1))
        return p;
    throw std::bad_alloc();
}
void* operator new[] (std::size_t n) { return operator new (n); }
void operator delete (void* p) noexcept { std::free (p); }
void operator delete[] (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }
void operator delete[] (void* p, std::size_t) noexcept { std::free (p); }

//==============================================================================
namespace
{
int nChecks = 0, nFailures = 0;

#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        ++nChecks;                                                             \
        if (! (cond))                                                          \
        {                                                                      \
            ++nFailures;                                                       \
            std::printf ("  FAIL %s:%d  %s  --  ", __FILE__, __LINE__, #cond); \
            std::printf (__VA_ARGS__);                                         \
            std::printf ("\n");                                                \
        }                                                                      \
    } while (0)

using petrichor::params::all;
using Proc = PetrichorAudioProcessor;

std::string fixturePath (const char* name) { return std::string (PETRICHOR_FIXTURE_DIR) + "/" + name; }

juce::MemoryBlock loadFixture (const char* name)
{
    juce::MemoryBlock mb;
    juce::File (fixturePath (name)).loadFileAsData (mb);
    return mb;
}

void setParam (Proc& p, const char* id, float value)
{
    auto* parameter = p.apvts.getParameter (id);
    parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
}

float getNormalised (Proc& p, const char* id) { return p.apvts.getParameter (id)->getValue(); }

float getPlain (Proc& p, const char* id) { return p.apvts.getRawParameterValue (id)->load(); }

std::vector<float> allNormalised (Proc& p)
{
    std::vector<float> v;
    for (const auto& s : all())
        v.push_back (getNormalised (p, s.id));
    return v;
}

void weatherOff (Proc& p)
{
    for (const char* id : { "wind_speed", "wind_air", "turbulence", "rain_rate", "rain_level" })
        setParam (p, id, 0.0f);
}

/** The engine's parameters as processBlock builds them from the processor's current values. */
petrichor::EngineParams engineParamsOf (Proc& p)
{
    petrichor::EngineParams e;
    for (const auto& s : all())
        e.*(s.field) = getPlain (p, s.id);
    return e;
}

//------------------------------------------------------------------------------
struct Event
{
    int sample;
    juce::MidiMessage message;
};

struct Output
{
    std::vector<float> l, r;

    bool finite() const
    {
        for (const auto* x : { &l, &r })
            for (float v : *x)
                if (! std::isfinite (v))
                    return false;
        return true;
    }
    float peak() const
    {
        float m = 0.0f;
        for (const auto* x : { &l, &r })
            for (float v : *x)
                m = std::max (m, std::abs (v));
        return m;
    }
    /** Largest |difference|, or 1e9 if the lengths differ. */
    double maxDiff (const Output& o) const
    {
        if (l.size() != o.l.size())
            return 1.0e9;
        double m = 0.0;
        for (size_t i = 0; i < l.size(); ++i)
            m = std::max ({ m, (double) std::abs (l[i] - o.l[i]), (double) std::abs (r[i] - o.r[i]) });
        return m;
    }
    bool same (const Output& o) const { return maxDiff (o) <= 0.0; }
    /** RMS level (dBFS) over [from, to) seconds of the mono sum. */
    double levelDb (double fs, double from, double to) const
    {
        const size_t a = (size_t) (from * fs), b = std::min ((size_t) (to * fs), l.size());
        double s = 0.0;
        for (size_t i = a; i < b; ++i)
        {
            const double m = 0.5 * ((double) l[i] + (double) r[i]);
            s += m * m;
        }
        return 10.0 * std::log10 (std::max (s / (double) std::max<size_t> (b - a, 1), 1.0e-30));
    }
    bool zeroBetween (size_t from, size_t to) const
    {
        for (size_t i = from; i < std::min (to, l.size()); ++i)
            if (std::fpclassify (l[i]) != FP_ZERO || std::fpclassify (r[i]) != FP_ZERO)
                return false;
        return true;
    }
};

constexpr double kFs = 48000.0;

/** A processor prepared at kFs, weather off unless asked. */
struct Host
{
    explicit Host (bool weather = false, int maxBlock = 512, bool mono = false)
    {
        if (mono)
        {
            juce::AudioProcessor::BusesLayout layout;
            layout.outputBuses.add (juce::AudioChannelSet::mono());
            p.setBusesLayout (layout);
        }
        if (! weather)
            weatherOff (p);
        p.setPlayConfigDetails (0, mono ? 1 : 2, kFs, maxBlock);
        p.prepareToPlay (kFs, maxBlock);
    }
    Proc p;
};

/** Renders numSamples through processBlock in blocks of blockSize, delivering `events` (absolute sample positions, in
    the order given for equal positions) as MidiBuffers with block-relative positions. */
Output renderProcessor (Proc& p, int numSamples, int blockSize, const std::vector<Event>& events)
{
    Output out;
    out.l.assign ((size_t) numSamples, 0.0f);
    out.r.assign ((size_t) numSamples, 0.0f);
    const bool mono = p.getTotalNumOutputChannels() == 1;
    juce::AudioBuffer<float> buffer (mono ? 1 : 2, blockSize);
    juce::MidiBuffer midi;
    midi.ensureSize (1 << 16);
    for (int start = 0; start < numSamples; start += blockSize)
    {
        const int n = std::min (blockSize, numSamples - start);
        midi.clear();
        for (const auto& e : events)
            if (e.sample >= start && e.sample < start + n)
                midi.addEvent (e.message, e.sample - start);
        buffer.setSize (buffer.getNumChannels(), n, false, false, true);
        buffer.clear();
        p.processBlock (buffer, midi);
        for (int i = 0; i < n; ++i)
        {
            out.l[(size_t) (start + i)] = buffer.getSample (0, i);
            out.r[(size_t) (start + i)] = buffer.getSample (mono ? 0 : 1, i);
        }
    }
    return out;
}

/** The expected engine calls for a MIDI message, written from the bytes (not from JUCE's helpers). */
void applyToEngine (petrichor::PetrichorEngine& e, const juce::MidiMessage& m)
{
    const auto* d = m.getRawData();
    if (m.getRawDataSize() < 3 || (d[0] & 0x80) == 0)
        return;
    const int status = d[0] & 0xF0, a = d[1], b = d[2];
    if (status == 0x90 && b > 0)      e.noteOn (a, b);
    else if (status == 0x80 || status == 0x90) e.noteOff (a);
    else if (status == 0xB0)
    {
        if (a == 64)       e.setSustainPedal (b >= 64);
        else if (a == 67)  e.setSoftPedal (b >= 64);
        else if (a == 120) e.fadeSoundOff();
        else if (a == 121) { e.setSustainPedal (false); e.setSoftPedal (false); }
        else if (a == 123) e.allNotesOff();
    }
}

/** The engine driven directly the way processBlock drives it (split at the events), blocks of blockSize. */
Output renderEngine (const petrichor::EngineParams& params, int numSamples, int blockSize, const std::vector<Event>& events)
{
    petrichor::PetrichorEngine e;
    e.prepare (kFs, 512);
    Output out;
    out.l.assign ((size_t) numSamples, 0.0f);
    out.r.assign ((size_t) numSamples, 0.0f);
    for (int start = 0; start < numSamples; start += blockSize)
    {
        const int n = std::min (blockSize, numSamples - start);
        e.setParams (params);
        int position = start;
        for (const auto& ev : events)
        {
            if (ev.sample < start || ev.sample >= start + n)
                continue;
            if (ev.sample > position)
            {
                e.process (out.l.data() + position, out.r.data() + position, ev.sample - position);
                position = ev.sample;
            }
            applyToEngine (e, ev.message);
        }
        if (position < start + n)
            e.process (out.l.data() + position, out.r.data() + position, start + n - position);
    }
    return out;
}

juce::MidiMessage on (int ch, int key, int vel)  { return juce::MidiMessage::noteOn (ch, key, (juce::uint8) vel); }
juce::MidiMessage off (int ch, int key)          { return juce::MidiMessage::noteOff (ch, key, (juce::uint8) 0); }
juce::MidiMessage cc (int ch, int number, int v) { return juce::MidiMessage::controllerEvent (ch, number, v); }

int samples (double seconds) { return (int) std::lround (seconds * kFs); }

//==============================================================================
// State
//==============================================================================

juce::MemoryBlock makeState (const std::function<void (juce::XmlElement&)>& edit, const juce::MemoryBlock& from)
{
    auto xml = juce::AudioProcessor::getXmlFromBinary (from.getData(), (int) from.getSize());
    juce::MemoryBlock out;
    if (xml != nullptr)
    {
        edit (*xml);
        juce::AudioProcessor::copyXmlToBinary (*xml, out);
    }
    return out;
}

juce::XmlElement* findParam (juce::XmlElement& xml, const char* id)
{
    for (auto* child : xml.getChildIterator())
        if (child->getStringAttribute ("id") == id)
            return child;
    return nullptr;
}

/** The v0 fixture's values: parameter i is at normalised fmod (0.137 + 0.311 i, 1) (Tests/fixtures/state_v0.bin). */
float fixtureNormalised (size_t i) { return std::fmod (0.137f + 0.311f * (float) i, 1.0f); }

void runState()
{
    std::printf ("State\n");

    // 27 parameters at seeded random values (and the extremes) round-trip to 1e-6 (normalised).
    {
        std::mt19937 rng (20261212u);
        std::uniform_real_distribution<float> u (0.0f, 1.0f);
        double worst = 0.0;
        for (int round = 0; round < 40; ++round)
        {
            Proc a, b;
            for (size_t i = 0; i < all().size(); ++i)
            {
                const float n = round == 0 ? 0.0f : round == 1 ? 1.0f : u (rng);
                a.apvts.getParameter (all()[i].id)->setValueNotifyingHost (n);
            }
            juce::MemoryBlock mb;
            a.getStateInformation (mb);
            b.setStateInformation (mb.getData(), (int) mb.getSize());
            for (const auto& s : all())
                worst = std::max (worst, (double) std::abs (getNormalised (a, s.id) - getNormalised (b, s.id)));
        }
        std::printf ("  %zu parameters, 40 patches: worst round-trip error %.2e (normalised)\n", all().size(), worst);
        CHECK (all().size() == 27, "27 parameters (%zu)", all().size());
        CHECK (worst <= 1.0e-6, "round-trip error %.2e", worst);
    }

    // The saved state carries stateVersion and pluginVersion.
    {
        Proc p;
        juce::MemoryBlock mb;
        p.getStateInformation (mb);
        auto xml = juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
        CHECK (xml != nullptr && xml->hasTagName ("PETRICHOR"), "root PETRICHOR");
        if (xml != nullptr)
        {
            CHECK (xml->getIntAttribute ("stateVersion", -1) == 1 && Proc::kStateVersion == 1, "stateVersion 1 (%d)", xml->getIntAttribute ("stateVersion", -1));
            CHECK (xml->getStringAttribute ("pluginVersion").isNotEmpty(), "pluginVersion present (\"%s\")", xml->getStringAttribute ("pluginVersion").toRawUTF8());
            int params = 0;
            for (auto* c : xml->getChildIterator())
                params += c->hasTagName ("PARAM") ? 1 : 0;
            CHECK (params == 27, "27 PARAM children (%d)", params);
            std::printf ("  state: stateVersion %d, pluginVersion %s, %d params\n", xml->getIntAttribute ("stateVersion"),
                         xml->getStringAttribute ("pluginVersion").toRawUTF8(), params);
        }
    }

    // v0: the fixture saved by the code before versioning (no stateVersion).
    const auto v0 = loadFixture ("state_v0.bin");
    CHECK (v0.getSize() > 0, "Tests/fixtures/state_v0.bin is present");
    {
        auto xml = juce::AudioProcessor::getXmlFromBinary (v0.getData(), (int) v0.getSize());
        CHECK (xml != nullptr && ! xml->hasAttribute ("stateVersion"), "the fixture has no stateVersion");
        Proc p;
        p.setStateInformation (v0.getData(), (int) v0.getSize());
        double worst = 0.0;
        for (size_t i = 0; i < all().size(); ++i)
            worst = std::max (worst, (double) std::abs (getNormalised (p, all()[i].id) - fixtureNormalised (i)));
        std::printf ("  v0 fixture: all 27 ids loaded, worst error %.2e\n", worst);
        CHECK (worst <= 1.0e-6, "v0 loads (worst %.2e)", worst);
        // ... and saves as v1.
        juce::MemoryBlock mb;
        p.getStateInformation (mb);
        auto saved = juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
        CHECK (saved != nullptr && saved->getIntAttribute ("stateVersion") == 1, "a v0 state is saved as v1");
    }

    // A newer version: the ids this build knows load, the unknown ones (a parameter, a child, an attribute) are ignored.
    {
        const auto v99 = makeState ([] (juce::XmlElement& x)
        {
            x.setAttribute ("stateVersion", 99);
            x.setAttribute ("pluginVersion", "9.9.9");
            x.setAttribute ("somethingNew", "yes");
            auto* extra = x.createNewChildElement ("PARAM");
            extra->setAttribute ("id", "future_knob");
            extra->setAttribute ("value", "3.5");
            x.createNewChildElement ("FUTURE")->setAttribute ("x", 1);
        }, v0);
        Proc p;
        p.setStateInformation (v99.getData(), (int) v99.getSize());
        double worst = 0.0;
        for (size_t i = 0; i < all().size(); ++i)
            worst = std::max (worst, (double) std::abs (getNormalised (p, all()[i].id) - fixtureNormalised (i)));
        CHECK (worst <= 1.0e-6, "v99 loads the ids it knows (worst %.2e)", worst);
        std::printf ("  v99 with an unknown id: known ids loaded, worst error %.2e\n", worst);
        // Garbage version numbers are treated as v0 and still load.
        for (const char* odd : { "abc", "-3", "0", "" })
        {
            const auto s = makeState ([odd] (juce::XmlElement& x) { x.setAttribute ("stateVersion", odd); }, v0);
            Proc q;
            q.setStateInformation (s.getData(), (int) s.getSize());
            CHECK (std::abs (getNormalised (q, "master") - fixtureNormalised (all().size() - 1)) <= 1.0e-6, "stateVersion \"%s\" loads", odd);
        }
    }

    // A missing id goes to its default, explicitly (the processor had another value).
    {
        Proc p;
        setParam (p, "rain_rate", 100.0f);
        setParam (p, "sustain", 2.5f);
        const auto missing = makeState ([] (juce::XmlElement& x)
        {
            x.removeChildElement (findParam (x, "rain_rate"), true);
            x.removeChildElement (findParam (x, "sustain"), true);
        }, v0);
        p.setStateInformation (missing.getData(), (int) missing.getSize());
        const auto& specs = all();
        for (const char* id : { "rain_rate", "sustain" })
            for (const auto& s : specs)
                if (std::strcmp (s.id, id) == 0)
                    CHECK (std::abs (getPlain (p, id) - s.defaultValue) < 1.0e-5f, "%s defaults when missing (%.4f)", id, getPlain (p, id));
        CHECK (std::abs (getNormalised (p, "master") - fixtureNormalised (all().size() - 1)) <= 1.0e-6, "the other ids load");
        // A PARAM with no value attribute is a missing id too.
        const auto noValue = makeState ([] (juce::XmlElement& x) { findParam (x, "resonance")->removeAttribute ("value"); }, v0);
        Proc q;
        setParam (q, "resonance", 0.9f);
        q.setStateInformation (noValue.getData(), (int) noValue.getSize());
        CHECK (std::abs (getPlain (q, "resonance") - 0.5f) < 1.0e-5f, "a PARAM without a value is a missing id (%.4f)", getPlain (q, "resonance"));
    }

    // NaN, inf and text go to the default; out of range is clamped.
    {
        const auto& specs = all();
        auto withValue = [&] (const char* id, const char* text)
        {
            const auto s = makeState ([=] (juce::XmlElement& x) { findParam (x, id)->setAttribute ("value", text); }, v0);
            auto p = std::make_unique<Proc>();
            p->setStateInformation (s.getData(), (int) s.getSize());
            return p;
        };
        for (const char* bad : { "nan", "NaN", "-nan", "inf", "-inf", "Infinity", "abc", "", "1e999", "--", "0x10", "1,5" })
        {
            bool allDefault = true;
            for (const auto& s : specs)
            {
                auto p = withValue (s.id, bad);
                if (std::abs (getPlain (*p, s.id) - s.defaultValue) > 1.0e-4f * std::max (1.0f, std::abs (s.defaultValue)))
                {
                    allDefault = false;
                    std::printf ("    %s = \"%s\" gave %.5f (default %.5f)\n", s.id, bad, getPlain (*p, s.id), s.defaultValue);
                }
            }
            CHECK (allDefault, "\"%s\" goes to the default, for every parameter", bad);
        }
        bool clamped = true;
        for (const auto& s : specs)
        {
            auto hi = withValue (s.id, "1000000"), lo = withValue (s.id, "-1000000");
            const float h = getPlain (*hi, s.id), l = getPlain (*lo, s.id);
            if (std::abs (h - s.max) > 1.0e-4f * std::max (1.0f, std::abs (s.max)) || std::abs (l - s.min) > 1.0e-4f * std::max (1.0f, std::abs (s.min)))
            {
                clamped = false;
                std::printf ("    %s: +1e6 gave %.5f (max %.5f), -1e6 gave %.5f (min %.5f)\n", s.id, h, s.max, l, s.min);
            }
        }
        CHECK (clamped, "out-of-range values are clamped to [min, max], for every parameter");
        std::printf ("  NaN / inf / text -> default, out of range -> clamped: checked for all %zu parameters\n", specs.size());
    }

    // Empty, truncated, random, wrong-root data changes nothing.
    {
        Proc p;
        p.setStateInformation (v0.getData(), (int) v0.getSize());
        const auto before = allNormalised (p);
        auto unchanged = [&] (const void* data, int size, const char* what)
        {
            p.setStateInformation (data, size);
            const bool same = allNormalised (p) == before;
            CHECK (same, "%s changes nothing", what);
            return same;
        };
        unchanged (nullptr, 0, "no data");
        unchanged (v0.getData(), 0, "size 0");
        unchanged (v0.getData(), -5, "negative size");
        const char one = 'x';
        unchanged (&one, 1, "one byte");

        // Every truncation of a v1 state (a v1 state's last bytes hold the closing tags).
        juce::MemoryBlock v1;
        {
            Proc q;
            q.setStateInformation (v0.getData(), (int) v0.getSize());
            q.getStateInformation (v1);
        }
        bool allTruncated = true;
        for (size_t len = 0; len < v1.getSize(); len += (len < 64 ? 1 : 13))
        {
            Proc dummy; // state at defaults: a truncated state must leave it at the defaults
            const auto def = allNormalised (dummy);
            dummy.setStateInformation (v1.getData(), (int) len);
            if (allNormalised (dummy) != def)
            {
                allTruncated = false;
                std::printf ("    truncation to %zu of %zu bytes changed the state\n", len, v1.getSize());
                break;
            }
        }
        CHECK (allTruncated, "every truncation of a state changes nothing");
        unchanged (v1.getData(), (int) v1.getSize() - 1, "a state without its last byte");

        // Random bytes: 1 KB, several seeds, with and without the binary header's magic.
        std::mt19937 rng (7u);
        bool randomOk = true;
        for (int round = 0; round < 50; ++round)
        {
            std::vector<unsigned char> junk (1024);
            for (auto& b : junk)
                b = (unsigned char) (rng() & 0xFF);
            if (round % 2)
            {
                const juce::uint32 magic = 0x21324356u, size = (juce::uint32) (round * 7);
                std::memcpy (junk.data(), &magic, 4);
                std::memcpy (junk.data() + 4, &size, 4);
            }
            p.setStateInformation (junk.data(), (int) junk.size());
            randomOk = randomOk && allNormalised (p) == before;
        }
        CHECK (randomOk, "1 KB of random bytes (50 seeds, half with a valid header) changes nothing");

        // Valid XML with the wrong root, and a right root with no PARAM children (which is a state of all defaults).
        juce::XmlElement wrong ("SOMETHING_ELSE");
        wrong.createNewChildElement ("PARAM")->setAttribute ("id", "master");
        juce::MemoryBlock wb;
        juce::AudioProcessor::copyXmlToBinary (wrong, wb);
        unchanged (wb.getData(), (int) wb.getSize(), "a wrong root tag");
        // Plain XML text (not the binary form) is not ours either.
        const auto text = juce::String ("<PETRICHOR><PARAM id=\"master\" value=\"3\"/></PETRICHOR>");
        unchanged (text.toRawUTF8(), (int) text.getNumBytesAsUTF8(), "plain XML text without the binary header");
    }
}

//==============================================================================
// Processor hygiene
//==============================================================================

/** Seconds from `from` to the last 100 ms block whose peak is above -90 dBFS. */
double tailOfA0 (double sustain, double rumbleDecay, double* peakDbOut = nullptr)
{
    Host h;
    setParam (h.p, "sustain", (float) sustain);
    setParam (h.p, "rumble_decay", (float) rumbleDecay);
    std::vector<Event> ev { { 0, cc (1, 64, 127) }, { 1, on (1, 21, 127) }, { samples (0.5), off (1, 21) } };
    const int total = samples (400.0), block = 512;
    const float threshold = std::pow (10.0f, -90.0f / 20.0f);
    juce::AudioBuffer<float> buffer (2, block);
    juce::MidiBuffer midi;
    size_t lastLoud = 0;
    float peak = 0.0f;
    size_t evIndex = 0;
    const int frame = samples (0.1);
    float framePeak = 0.0f;
    int inFrame = 0;
    size_t quietSamples = 0;
    for (int start = 0; start < total; start += block)
    {
        midi.clear();
        while (evIndex < ev.size() && ev[evIndex].sample < start + block)
            midi.addEvent (ev[evIndex].message, ev[evIndex].sample - start), ++evIndex;
        buffer.clear();
        h.p.processBlock (buffer, midi);
        for (int i = 0; i < block; ++i)
        {
            const float v = std::max (std::abs (buffer.getSample (0, i)), std::abs (buffer.getSample (1, i)));
            peak = std::max (peak, v);
            framePeak = std::max (framePeak, v);
            if (++inFrame == frame)
            {
                if (framePeak > threshold)
                    lastLoud = (size_t) (start + i), quietSamples = 0;
                else
                    quietSamples += (size_t) frame;
                framePeak = 0.0f;
                inFrame = 0;
            }
        }
        if (quietSamples > (size_t) samples (30.0))
            break;
    }
    if (peakDbOut != nullptr)
        *peakDbOut = 20.0 * std::log10 (std::max (peak, 1.0e-9f));
    return ((double) lastLoud - (double) samples (0.5)) / kFs;
}

void runHygiene()
{
    std::printf ("Processor hygiene\n");

    // Latency 0; the buses.
    {
        Proc p;
        CHECK (p.getLatencySamples() == 0, "latency is 0 (%d)", p.getLatencySamples());
        CHECK (p.acceptsMidi() && ! p.producesMidi() && ! p.isMidiEffect(), "a synth: MIDI in, none out");
        juce::AudioProcessor::BusesLayout stereo, mono, none, surround;
        stereo.outputBuses.add (juce::AudioChannelSet::stereo());
        mono.outputBuses.add (juce::AudioChannelSet::mono());
        surround.outputBuses.add (juce::AudioChannelSet::create5point1());
        CHECK (p.checkBusesLayoutSupported (stereo) && p.checkBusesLayoutSupported (mono) && ! p.checkBusesLayoutSupported (surround),
               "stereo and mono outputs are supported, 5.1 is not");
    }

    // A note at offset k has no output before k (weather off); the first sound comes after it.
    {
        for (int k : { 0, 1, 31, 32, 100, 511 })
        {
            Host h;
            const auto out = renderProcessor (h.p, 2048, 512, { { k, on (1, 60, 100) } });
            CHECK (out.zeroBetween (0, (size_t) k), "offset %d: exact silence before the note", k);
            CHECK (! out.zeroBetween ((size_t) k, 2048), "offset %d: the note sounds", k);
        }
        std::printf ("  notes at offsets 0, 1, 31, 32, 100, 511: silent before, sounding after\n");
    }

    // reset(): every voice silent within 5 ms (weather off: exactly), the next note plays, the weather continues.
    {
        Host h;
        auto pre = renderProcessor (h.p, samples (0.5), 512,
                                    { { 0, cc (1, 64, 127) }, { 0, on (1, 36, 127) }, { 0, on (1, 60, 100) }, { 0, on (1, 64, 100) } });
        h.p.reset();
        const auto post = renderProcessor (h.p, samples (0.5), 512, {});
        CHECK (pre.levelDb (kFs, 0.4, 0.5) > -60.0, "the chord sounded (%.1f dB)", pre.levelDb (kFs, 0.4, 0.5));
        CHECK (post.zeroBetween ((size_t) samples (0.005), post.l.size()), "reset(): exactly silent within 5 ms");
        const auto next = renderProcessor (h.p, samples (0.3), 512, { { 0, on (1, 67, 100) } });
        CHECK (next.levelDb (kFs, 0.1, 0.3) > -60.0, "the next note plays after reset() (%.1f dB)", next.levelDb (kFs, 0.1, 0.3));

        Host w (true);
        renderProcessor (w.p, samples (0.5), 512, { { 0, on (1, 60, 100) } });
        w.p.reset();
        const auto wx = renderProcessor (w.p, samples (1.0), 512, {});
        CHECK (wx.levelDb (kFs, 0.5, 1.0) > -80.0, "the weather goes on after reset() (%.1f dB)", wx.levelDb (kFs, 0.5, 1.0));
        std::printf ("  reset(): silent within 5 ms, next note plays, weather continues (%.1f dB)\n", wx.levelDb (kFs, 0.5, 1.0));
    }

    // reset() from another thread while processBlock runs: finite output, no allocation.
    {
        Host h (true);
        std::atomic<bool> go { false };
        std::thread t ([&] { while (! go.load()) {} for (int i = 0; i < 1000; ++i) { h.p.reset(); std::this_thread::yield(); } });
        juce::AudioBuffer<float> blk (2, 64);
        juce::MidiBuffer m;
        m.ensureSize (1024);
        bool finite = true;
        long allocs = 0;
        go = true;
        for (int i = 0; i < 1000; ++i)
        {
            m.clear();
            if (i % 50 == 0)
                m.addEvent (on (1, 40 + i % 40, 100), 3);
            blk.clear();
            AllocationScope scope;
            h.p.processBlock (blk, m);
            allocs += scope.count();
            for (int c = 0; c < 2; ++c)
                for (int j = 0; j < 64; ++j)
                    finite = finite && std::isfinite (blk.getSample (c, j));
        }
        t.join();
        CHECK (finite, "1000 reset() calls from another thread during 1000 blocks: finite output");
        CHECK (allocs == 0, "... and %ld allocations", allocs);
    }

    // The tail: the formula against the measured render (A0 V127, pedal down, weather off, to -90 dBFS after the note-off).
    {
        bool covers = true, tight = true;
        for (const auto& c : { std::pair<double, double> { 0.3, 3.5 }, { 1.0, 3.5 }, { 2.0, 0.5 }, { 3.0, 3.5 }, { 3.0, 12.0 } })
        {
            double peakDb = 0.0;
            const double measured = tailOfA0 (c.first, c.second, &peakDb);
            Proc p;
            setParam (p, "sustain", (float) c.first);
            setParam (p, "rumble_decay", (float) c.second);
            const double reported = p.getTailLengthSeconds();
            std::printf ("  tail: sustain %.1f, rumble decay %.1f: -90 dBFS %.1f s after the note-off (peak %.1f dBFS); reported %.1f s\n",
                         c.first, c.second, measured, peakDb, reported);
            CHECK (std::abs (reported - Proc::tailSeconds (c.first, c.second)) < 1.0e-3, "getTailLengthSeconds is the formula");
            covers = covers && reported >= measured + c.second;
            tight = tight && reported <= measured + 8.0 + c.second;
        }
        CHECK (covers, "the reported tail covers the measured one (and Rumble Decay on top)");
        CHECK (tight, "the reported tail is within 8 s + Rumble Decay of the measured one");
        Proc d;
        CHECK (std::abs (d.getTailLengthSeconds() - Proc::tailSeconds (1.0, 3.5)) < 1.0e-3, "the defaults give the formula at Sustain 1");
    }

    // processBlock: 0 samples, more samples than prepared, a mono bus; finite, no allocation.
    {
        Host h (true, 512);
        juce::MidiBuffer midi;
        midi.ensureSize (4096);
        midi.addEvent (on (1, 60, 100), 0);
        {
            juce::AudioBuffer<float> zero (2, 0);
            AllocationScope scope;
            h.p.processBlock (zero, midi);
            CHECK (scope.count() == 0, "0 samples: %ld allocations", scope.count());
        }
        // The note-on in the zero-length block was handled (events clamp to the block end); a second block plays it.
        juce::AudioBuffer<float> b (2, 512);
        midi.clear();
        b.clear();
        h.p.processBlock (b, midi);
        CHECK (b.findMinMax (0, 0, 512).getLength() > 0.0f, "an event in a 0-sample block is not lost");

        // 8192 samples in a block prepared for 512: finite, the same as sixteen 512 blocks, no allocation.
        Host big (false, 512), small (false, 512);
        std::vector<Event> ev { { 0, cc (1, 64, 127) }, { 5, on (1, 60, 100) }, { 3000, on (1, 36, 127) }, { 7000, off (1, 60) } };
        juce::AudioBuffer<float> huge (2, 8192);
        huge.clear();
        juce::MidiBuffer m2;
        m2.ensureSize (4096);
        for (const auto& e : ev)
            m2.addEvent (e.message, e.sample);
        {
            AllocationScope scope;
            big.p.processBlock (huge, m2);
            CHECK (scope.count() == 0, "8192 samples after 512: %ld allocations", scope.count());
        }
        const auto ref = renderProcessor (small.p, 8192, 512, ev);
        Output o;
        o.l.assign (huge.getReadPointer (0), huge.getReadPointer (0) + 8192);
        o.r.assign (huge.getReadPointer (1), huge.getReadPointer (1) + 8192);
        CHECK (o.finite() && o.peak() > 0.0f && o.peak() <= 1.0f, "8192 in one block: finite, peak %.3f", o.peak());
        CHECK (o.maxDiff (ref) <= 1.0e-6, "8192 in one block equals sixteen blocks of 512 (diff %.2e)", o.maxDiff (ref));
        std::printf ("  8192 samples in a 512-prepared processor: finite, diff against 16 x 512 %.2e, no allocation\n", o.maxDiff (ref));

        // No allocation across ordinary blocks with events, a held UI key and parameter changes.
        {
            Host a (true, 512);
            juce::MidiBuffer m3;
            m3.ensureSize (4096);
            juce::AudioBuffer<float> blk (2, 512);
            a.p.keyboardState.noteOn (1, 64, 0.7f);
            long total = 0;
            for (int i = 0; i < 40; ++i)
            {
                m3.clear();
                if (i % 3 == 0)
                    m3.addEvent (on (1, 40 + i, 90), 17);
                if (i == 20)
                    m3.addEvent (cc (1, 64, 127), 100);
                blk.clear();
                setParam (a.p, "wind_speed", (float) (i % 20));
                AllocationScope scope;
                a.p.processBlock (blk, m3);
                total += scope.count();
            }
            CHECK (total == 0, "40 blocks with MIDI, a UI key and parameter changes: %ld allocations", total);
        }

        // Mono: finite, no allocation, the fold of the stereo render.
        Host mono (false, 512, true), st (false, 512);
        std::vector<Event> ev2 { { 10, on (1, 60, 100) }, { 700, on (1, 72, 100) } };
        CHECK (mono.p.getTotalNumOutputChannels() == 1, "the mono layout took (%d channels)", mono.p.getTotalNumOutputChannels());
        const auto mo = renderProcessor (mono.p, 4096, 512, ev2);
        const auto so = renderProcessor (st.p, 4096, 512, ev2);
        double worst = 0.0;
        for (size_t i = 0; i < so.l.size(); ++i)
            worst = std::max (worst, (double) std::abs (mo.l[i] - 0.5f * (so.l[i] + so.r[i])));
        CHECK (mo.finite() && mo.peak() > 0.0f, "mono: finite and sounding");
        CHECK (worst <= 1.0e-6, "mono is the mid of the stereo render (diff %.2e)", worst);
        juce::AudioBuffer<float> mb (1, 4096);
        juce::MidiBuffer m4;
        m4.ensureSize (4096);
        m4.addEvent (on (1, 48, 100), 3);
        mb.clear();
        {
            AllocationScope scope;
            mono.p.processBlock (mb, m4); // 4096 samples through the 256-sample fold-down scratch
            CHECK (scope.count() == 0, "mono 4096 samples: %ld allocations", scope.count());
        }
        std::printf ("  mono bus: finite, equals the stereo mid within %.2e, no allocation\n", worst);

        // Zero channels and extra channels: no crash, extras cleared.
        {
            juce::AudioBuffer<float> none (0, 64);
            juce::MidiBuffer m5;
            h.p.processBlock (none, m5);
            juce::AudioBuffer<float> six (6, 64);
            for (int c = 0; c < 6; ++c)
                for (int i = 0; i < 64; ++i)
                    six.setSample (c, i, 0.5f);
            h.p.processBlock (six, m5);
            bool cleared = true;
            for (int c = 2; c < 6; ++c)
                for (int i = 0; i < 64; ++i)
                    cleared = cleared && std::fpclassify (six.getSample (c, i)) == FP_ZERO;
            CHECK (cleared, "channels beyond two are cleared");
        }
    }
}

//==============================================================================
// MIDI through the processor
//==============================================================================

/** Processor output against the engine driven directly with the same events: bit-identical. */
bool matchesEngine (const char* what, const std::vector<Event>& events, double seconds, int block = 512, bool weather = false)
{
    Host h (weather);
    const int n = samples (seconds);
    const auto viaProcessor = renderProcessor (h.p, n, block, events);
    const auto direct = renderEngine (engineParamsOf (h.p), n, block, events);
    const double diff = viaProcessor.maxDiff (direct);
    CHECK (viaProcessor.finite(), "%s: finite", what);
    CHECK (diff <= 0.0, "%s: processor and engine differ by %.3e", what, diff);
    return diff <= 0.0;
}

void runMidi()
{
    std::printf ("MIDI through the processor\n");

    // Notes on all 16 channels (one key each), a note-off on another channel than its note-on; the channel is ignored.
    {
        std::vector<Event> ev;
        for (int ch = 1; ch <= 16; ++ch)
            ev.push_back ({ 100 * ch, on (ch, 40 + 3 * ch, 60 + 4 * ch) });
        for (int ch = 1; ch <= 16; ch += 2)
            ev.push_back ({ samples (0.5) + 50 * ch, off (1 + (ch % 16), 40 + 3 * ch) });
        matchesEngine ("16 channels", ev, 1.5);
        // The same notes all on channel 1 sound the same.
        Host a, b;
        std::vector<Event> ev1;
        for (const auto& e : ev)
            ev1.push_back ({ e.sample, e.message.isNoteOn() ? on (1, e.message.getNoteNumber(), e.message.getVelocity()) : off (1, e.message.getNoteNumber()) });
        CHECK (renderProcessor (a.p, samples (1.5), 512, ev).same (renderProcessor (b.p, samples (1.5), 512, ev1)), "the channel makes no difference");
    }

    // Note-on with velocity 0 is a note-off; a repeated note-on re-strikes one voice; one note-off after two note-ons.
    {
        Host a, b;
        const auto withV0 = renderProcessor (a.p, samples (2.0), 512, { { 0, on (1, 60, 100) }, { samples (0.5), on (1, 60, 0) } });
        const auto withOff = renderProcessor (b.p, samples (2.0), 512, { { 0, on (1, 60, 100) }, { samples (0.5), off (1, 60) } });
        CHECK (withV0.same (withOff), "note-on velocity 0 is a note-off");
        CHECK (a.p.getTelemetry().strikeCount.load() == 1, "V0 is not a strike (%u)", a.p.getTelemetry().strikeCount.load());

        Host rep;
        std::vector<Event> ev;
        for (int i = 0; i < 10; ++i)
            ev.push_back ({ i * samples (0.02), on (1, 60, 90) });
        const auto o = renderProcessor (rep.p, samples (0.3), 512, ev);
        CHECK (rep.p.getTelemetry().strikeCount.load() == 10 && rep.p.getTelemetry().activeVoices.load() <= 1,
               "10 repeats: %u strikes, %d voices", rep.p.getTelemetry().strikeCount.load(), rep.p.getTelemetry().activeVoices.load());
        CHECK (o.finite() && o.peak() <= 1.0f, "repeats stay finite, peak %.3f", o.peak());
        matchesEngine ("repeated note-on", ev, 0.3);

        Host stuck;
        renderProcessor (stuck.p, samples (0.3), 512, { { 0, on (1, 60, 100) }, { samples (0.1), on (1, 60, 100) }, { samples (0.2), off (1, 60) } });
        int idleAt = -1;
        for (int s = 1; s <= 40 && idleAt < 0; ++s)
        {
            renderProcessor (stuck.p, samples (1.0), 512, {});
            if (stuck.p.getTelemetry().activeVoices.load() == 0)
                idleAt = s;
        }
        CHECK (idleAt > 0, "one note-off after two note-ons leaves no stuck voice (idle at %d s)", idleAt);
    }

    // CC64: >= 64 down, < 64 up; the values 0, 40, 63, 64, 90, 127, each against the engine; and the jitter.
    {
        const int values[] = { 0, 40, 63, 64, 90, 127 };
        std::vector<Output> outs;
        for (int v : values)
        {
            Host h;
            outs.push_back (renderProcessor (h.p, samples (2.3), 512,
                                             { { 0, on (1, 60, 100) }, { samples (0.3), cc (1, 64, v) }, { samples (0.3) + 1, off (1, 60) } }));
            matchesEngine ("CC64", { { 0, on (1, 60, 100) }, { samples (0.3), cc (1, 64, v) }, { samples (0.3) + 1, off (1, 60) } }, 2.3);
        }
        const double down = outs[5].levelDb (kFs, 2.0, 2.3), up = outs[0].levelDb (kFs, 2.0, 2.3);
        std::printf ("  CC64: tail at 2 s %.1f dB pedal down, %.1f dB up\n", down, up);
        CHECK (down > up + 20.0, "a pedal held down sustains the note (%.1f against %.1f dB)", down, up);
        for (size_t i = 0; i < 6; ++i)
            CHECK (outs[i].same (outs[values[i] >= 64 ? 5 : 0]), "CC64 = %d acts as pedal %s", values[i], values[i] >= 64 ? "down" : "up");
        // 60 / 65 / 62 / 66 toggles at each crossing, as 0 / 127 / 0 / 127.
        auto scenario = [] (const std::vector<int>& vs)
        {
            std::vector<Event> ev { { 0, on (1, 60, 100) }, { samples (0.2), off (1, 60) } };
            int t = 1;
            for (int v : vs)
                ev.push_back ({ samples (0.1 * t++), cc (1, 64, v) });
            return ev;
        };
        Host a, b;
        CHECK (renderProcessor (a.p, samples (1.5), 512, scenario ({ 60, 65, 62, 66 })).same (renderProcessor (b.p, samples (1.5), 512, scenario ({ 0, 127, 0, 127 }))),
               "60 / 65 / 62 / 66 toggles the pedal at each crossing");
        Host c, d;
        CHECK (renderProcessor (c.p, samples (1.5), 512, scenario ({ 127, 100, 64 })).same (renderProcessor (d.p, samples (1.5), 512, scenario ({ 127 }))),
               "a repeated pedal-down changes nothing");
        // The pedal on a channel other than 1.
        matchesEngine ("CC64 on channel 9", { { 0, on (3, 60, 100) }, { 500, cc (9, 64, 127) }, { samples (0.3), off (5, 60) } }, 1.5);
    }

    // CC67: down at >= 64; only notes struck while it is down change.
    {
        auto run = [] (int value)
        {
            Host h;
            return renderProcessor (h.p, samples (1.5), 512, { { 0, on (1, 60, 100) }, { samples (0.5), cc (1, 67, value) }, { samples (0.6), on (1, 64, 100) } });
        };
        const auto plain = run (0), nearly = run (63), soft = run (127);
        CHECK (plain.same (nearly), "CC67 = 63 is not the soft pedal");
        CHECK (! plain.same (soft), "a note struck with the soft pedal down changes");
        Output p2, s2;
        {
            Host h;
            p2 = renderProcessor (h.p, samples (0.6), 512, { { 0, on (1, 60, 100) }, { samples (0.5), cc (1, 67, 0) } });
            Host g;
            s2 = renderProcessor (g.p, samples (0.6), 512, { { 0, on (1, 60, 100) }, { samples (0.5), cc (1, 67, 127) } });
        }
        CHECK (p2.same (s2), "the held note is untouched by the soft pedal");
        matchesEngine ("CC67", { { 0, on (1, 60, 100) }, { samples (0.5), cc (1, 67, 127) }, { samples (0.6), on (1, 64, 100) } }, 1.5);
    }

    // CC120: a 3 ms fade then silence (weather off: exactly zero within 5 ms), the weather keeps sounding.
    {
        const int t0 = samples (1.0);
        std::vector<Event> ev { { 0, cc (1, 64, 127) }, { 0, on (1, 36, 127) }, { 1, on (1, 60, 100) }, { 2, on (1, 21, 127) }, { t0, cc (1, 120, 0) } };
        Host h;
        const auto o = renderProcessor (h.p, samples (3.0), 512, ev);
        CHECK (o.levelDb (kFs, 0.9, 1.0) > -60.0, "the chord sounded before CC120 (%.1f dB)", o.levelDb (kFs, 0.9, 1.0));
        CHECK (o.zeroBetween ((size_t) (t0 + samples (0.005)), o.l.size()), "CC120: exactly silent 5 ms later");
        CHECK (h.p.getTelemetry().activeVoices.load() == 0, "CC120: no voice left (%d)", h.p.getTelemetry().activeVoices.load());
        // After it the next notes are fresh and the pedal is up.
        std::vector<Event> next { { 0, on (1, 60, 100) }, { samples (0.3), off (1, 60) } };
        const auto n = renderProcessor (h.p, samples (2.5), 512, next);
        CHECK (n.levelDb (kFs, 0.1, 0.3) > -70.0 && n.levelDb (kFs, 2.2, 2.5) < n.levelDb (kFs, 0.1, 0.3) - 30.0,
               "a note after CC120 plays and is damped on its note-off");
        matchesEngine ("CC120", ev, 3.0);
        Host w (true);
        const auto wo = renderProcessor (w.p, samples (1.6), 512, ev);
        CHECK (wo.levelDb (kFs, 1.2, 1.6) > -80.0, "the weather keeps sounding after CC120 (%.1f dB)", wo.levelDb (kFs, 1.2, 1.6));
        matchesEngine ("CC120 with the weather", ev, 1.6, 512, true);
        std::printf ("  CC120: exactly silent 5 ms later, weather %.1f dB afterwards\n", wo.levelDb (kFs, 1.2, 1.6));
    }

    // CC123: every key released, pedals lifted, no voice held after. CC121: pedals up, held keys keep sounding.
    {
        std::vector<Event> chord { { 0, cc (1, 64, 127) }, { 0, on (1, 36, 127) }, { 0, on (1, 60, 100) }, { 0, on (1, 64, 100) }, { 0, on (1, 67, 100) } };
        auto with = [&] (int controller)
        {
            auto ev = chord;
            if (controller >= 0)
                ev.push_back ({ samples (1.0), cc (1, controller, 0) });
            return ev;
        };
        Host held, freed;
        const auto a = renderProcessor (held.p, samples (4.0), 512, with (-1));
        const auto b = renderProcessor (freed.p, samples (4.0), 512, with (123));
        std::printf ("  CC123: chord at 3.5 s %.1f dB held, %.1f dB after all-notes-off\n", a.levelDb (kFs, 3.5, 4.0), b.levelDb (kFs, 3.5, 4.0));
        CHECK (b.levelDb (kFs, 3.5, 4.0) < a.levelDb (kFs, 3.5, 4.0) - 20.0, "CC123 releases the keys and lifts the pedal");
        matchesEngine ("CC123", with (123), 4.0);
        int idleAt = -1;
        for (int s = 1; s <= 30 && idleAt < 0; ++s)
        {
            renderProcessor (freed.p, samples (1.0), 512, {});
            if (freed.p.getTelemetry().activeVoices.load() == 0)
                idleAt = s;
        }
        CHECK (idleAt > 0, "no voice is held after CC123 (idle within 30 s)");

        // CC121: held keys keep sounding, the pedal is lifted.
        std::vector<Event> keys { { 0, cc (1, 64, 127) }, { 1, on (1, 60, 100) }, { 2, on (1, 64, 100) }, { samples (0.3), off (1, 64) } };
        auto keysWith = [&] (bool reset)
        {
            auto ev = keys;
            if (reset)
                ev.push_back ({ samples (1.0), cc (1, 121, 0) });
            return ev;
        };
        Host r1, r2;
        const auto pedalDown = renderProcessor (r1.p, samples (3.0), 512, keysWith (false));
        const auto lifted = renderProcessor (r2.p, samples (3.0), 512, keysWith (true));
        CHECK (lifted.levelDb (kFs, 2.5, 3.0) < pedalDown.levelDb (kFs, 2.5, 3.0) - 1.0, "CC121 lifts the pedal: the released key is damped");
        CHECK (lifted.levelDb (kFs, 2.5, 3.0) > -70.0, "CC121: the held key keeps sounding (%.1f dB)", lifted.levelDb (kFs, 2.5, 3.0));
        matchesEngine ("CC121", keysWith (true), 3.0);
    }

    // Note-on and note-off at the same sample, in both orders: the buffer's order is kept.
    {
        const int at = 1000;
        const std::vector<Event> onOff { { at, on (1, 60, 100) }, { at, off (1, 60) } };
        const std::vector<Event> offOn { { at, off (1, 60) }, { at, on (1, 60, 100) } };
        matchesEngine ("note-on then note-off at one sample", onOff, 1.5);
        matchesEngine ("note-off then note-on at one sample", offOn, 1.5);
        // With the key already down: the off-then-on order re-strikes, the on-then-off order ends held.
        const std::vector<Event> held { { 0, on (1, 60, 100) }, { at, on (1, 60, 90) }, { at, off (1, 60) } };
        const std::vector<Event> held2 { { 0, on (1, 60, 100) }, { at, off (1, 60) }, { at, on (1, 60, 90) } };
        matchesEngine ("re-strike then release at one sample", held, 2.0);
        matchesEngine ("release then re-strike at one sample", held2, 2.0);
        Host a, b;
        const auto x = renderProcessor (a.p, samples (2.0), 512, held);
        const auto y = renderProcessor (b.p, samples (2.0), 512, held2);
        CHECK (! x.same (y), "the two orders sound different");
        CHECK (x.levelDb (kFs, 1.6, 2.0) < y.levelDb (kFs, 1.6, 2.0) - 20.0, "on, off ends released (%.1f dB); off, on holds (%.1f dB)",
               x.levelDb (kFs, 1.6, 2.0), y.levelDb (kFs, 1.6, 2.0));
        // The same in a 4096 block with the events in the middle, and in blocks of 7.
        matchesEngine ("same-sample pair in blocks of 7", held2, 1.0, 7);
        matchesEngine ("same-sample pair in a 4096 block", held, 1.0, 4096);
    }

    // 1000 events (notes on all channels, pedals, CCs, other messages) in one 4096 block, plus the block-size sweep.
    {
        std::mt19937 rng (1234u);
        std::vector<Event> ev;
        for (int i = 0; i < 1000; ++i)
        {
            const int s = (int) (rng() % 4096u), ch = 1 + (int) (rng() % 16u);
            switch (rng() % 10u)
            {
                case 0: case 1: case 2: case 3: ev.push_back ({ s, on (ch, 21 + (int) (rng() % 88u), 1 + (int) (rng() % 127u)) }); break;
                case 4: case 5: case 6:         ev.push_back ({ s, off (ch, 21 + (int) (rng() % 88u)) }); break;
                case 7:                         ev.push_back ({ s, cc (ch, 64, (int) (rng() % 128u)) }); break;
                case 8:                         ev.push_back ({ s, cc (ch, 67, (int) (rng() % 128u)) }); break;
                default:                        ev.push_back ({ s, on (ch, 21 + (int) (rng() % 88u), 0) }); break;
            }
        }
        std::stable_sort (ev.begin(), ev.end(), [] (const Event& a, const Event& b) { return a.sample < b.sample; });
        Host h;
        const auto o = renderProcessor (h.p, 4096 * 6, 4096, ev);
        CHECK (o.finite() && o.peak() <= 1.0f, "1000 events in a 4096 block: finite, peak %.3f", o.peak());
        std::printf ("  1000 events in one 4096 block: peak %.3f, %u strikes, %d voices\n", o.peak(), h.p.getTelemetry().strikeCount.load(),
                     h.p.getTelemetry().activeVoices.load());
        matchesEngine ("1000 events in one 4096 block", ev, 4096.0 * 6 / kFs, 4096);
        matchesEngine ("1000 events in blocks of 64", ev, 4096.0 * 6 / kFs, 64);
        // No allocation with 1000 events in a pre-sized buffer.
        {
            Host g;
            juce::MidiBuffer big;
            big.ensureSize (1 << 16);
            for (const auto& e : ev)
                big.addEvent (e.message, e.sample);
            juce::AudioBuffer<float> blk (2, 4096);
            blk.clear();
            AllocationScope scope;
            g.p.processBlock (blk, big);
            CHECK (scope.count() == 0, "1000 events in one block: %ld allocations", scope.count());
        }
    }

    // Messages the plug-in does not use, and positions outside the block, change nothing.
    {
        std::vector<Event> base { { 100, on (1, 60, 100) }, { samples (0.4), off (1, 60) } };
        auto noisy = base;
        noisy.push_back ({ 50, juce::MidiMessage::pitchWheel (1, 16000) });
        noisy.push_back ({ 60, juce::MidiMessage::channelPressureChange (1, 99) });
        noisy.push_back ({ 70, juce::MidiMessage::aftertouchChange (1, 60, 40) });
        noisy.push_back ({ 80, juce::MidiMessage::programChange (1, 5) });
        noisy.push_back ({ 90, cc (1, 7, 12) });   // volume
        noisy.push_back ({ 91, cc (1, 1, 100) });  // mod wheel
        noisy.push_back ({ 92, cc (1, 66, 127) }); // sostenuto: not implemented, ignored
        const juce::uint8 sysex[] = { 0x01, 0x02, 0x03 };
        noisy.push_back ({ 95, juce::MidiMessage::createSysExMessage (sysex, 3) });
        noisy.push_back ({ 96, juce::MidiMessage::midiClock() });
        Host a, b;
        CHECK (renderProcessor (a.p, samples (1.0), 512, base).same (renderProcessor (b.p, samples (1.0), 512, noisy)),
               "pitch bend, pressure, program change, other CCs, sysex and clock change nothing");
        // Keys 0 to 127 at V1 / 64 / 127 through the processor stay finite and within 1.
        bool ok = true;
        for (int vel : { 1, 64, 127 })
        {
            Host k (true);
            std::vector<Event> ev { { 0, cc (1, 64, 127) } };
            for (int key = 0; key < 128; key += 3)
                ev.push_back ({ 10 + key * 20, on (1, key, vel) });
            const auto o = renderProcessor (k.p, samples (1.5), 512, ev);
            ok = ok && o.finite() && o.peak() <= 1.0f;
        }
        CHECK (ok, "keys 0 to 127 at V 1 / 64 / 127: finite, peak <= 1");
        // An event placed after the end of its block is applied at the block's end, not lost (host bug tolerance).
        Host late;
        juce::MidiBuffer midi;
        midi.ensureSize (1024);
        midi.addEvent (on (1, 60, 100), 5000); // block of 256
        juce::AudioBuffer<float> blk (2, 256);
        blk.clear();
        late.p.processBlock (blk, midi);
        blk.clear();
        juce::MidiBuffer none;
        late.p.processBlock (blk, none);
        CHECK (late.p.getTelemetry().strikeCount.load() == 1, "an event beyond its block is applied (%u strikes)", late.p.getTelemetry().strikeCount.load());
    }

    // The editor's keyboard: keyboardState merges into the block at sample 0, and the editor's destructor releases held keys.
    {
        Host a, b;
        a.p.keyboardState.noteOn (1, 60, 0.8f);
        const int vel = juce::MidiMessage::floatValueToMidiByte (0.8f);
        const auto viaKeyboard = renderProcessor (a.p, samples (0.5), 512, {});
        const auto viaMidi = renderProcessor (b.p, samples (0.5), 512, { { 0, on (1, 60, vel) } });
        CHECK (viaKeyboard.same (viaMidi), "a keyboardState note-on is merged as a MIDI note-on at the block's start");
        a.p.keyboardState.noteOff (1, 60, 0.0f);
        b.p.keyboardState.noteOff (1, 60, 0.0f);
        const auto k2 = renderProcessor (a.p, samples (0.5), 512, {});
        const auto m2 = renderProcessor (b.p, samples (0.5), 512, { { 0, off (1, 60) } });
        CHECK (k2.same (m2), "a keyboardState note-off is merged too");
        CHECK (a.p.keyboardState.isNoteOn (1, 60) == false, "the keyboard state shows the key up");

        // The editor.
        Host h;
        double heldDb = 0.0;
        {
            std::unique_ptr<PetrichorAudioProcessorEditor> editor (static_cast<PetrichorAudioProcessorEditor*> (h.p.createEditor()));
            CHECK (editor != nullptr, "the editor was created");
            CHECK (editor->getWidth() == 1120 && editor->getHeight() == 740, "the editor opens at 1120 x 740 (%d x %d)", editor->getWidth(), editor->getHeight());
            editor->uiNoteOn (60, 100);
            editor->uiNoteOn (64, 80);
            editor->uiNoteOn (200, 500); // clamped to 127 and 127
            editor->uiNoteOff (64);
            CHECK (h.p.keyboardState.isNoteOn (1, 60) && ! h.p.keyboardState.isNoteOn (1, 64) && h.p.keyboardState.isNoteOn (1, 127),
                   "the UI's notes reach keyboardState");
            const auto played = renderProcessor (h.p, samples (0.3), 512, {});
            heldDb = played.levelDb (kFs, 0.1, 0.3);
            CHECK (heldDb > -60.0, "the UI's notes sound (%.1f dB)", heldDb);
            // Destroyed here with C4 and the clamped top key still held.
        }
        CHECK (! h.p.keyboardState.isNoteOn (1, 60) && ! h.p.keyboardState.isNoteOn (1, 127), "the editor's destructor released the keys it held");
        const auto afterwards = renderProcessor (h.p, samples (3.0), 512, {});
        CHECK (afterwards.levelDb (kFs, 2.7, 3.0) < heldDb - 20.0, "the released keys are damped (%.1f dB)", afterwards.levelDb (kFs, 2.7, 3.0));
    }
}

} // namespace

//==============================================================================
int main (int argc, char** argv)
{
    std::setvbuf (stdout, nullptr, _IOLBF, 0); // the editor's web helper forks: no unflushed text to duplicate
    juce::ScopedJuceInitialiser_GUI juceInit;
    const juce::String filter = argc > 1 ? juce::String (argv[1]).toLowerCase() : juce::String();
    auto wanted = [&] (const char* name) { return filter.isEmpty() || juce::String (name).contains (filter); };

    if (wanted ("state"))   runState();
    if (wanted ("hygiene")) runHygiene();
    if (wanted ("midi"))    runMidi();

    std::printf ("%d checks, %d failures\n", nChecks, nFailures);
    return nFailures == 0 ? 0 : 1;
}
