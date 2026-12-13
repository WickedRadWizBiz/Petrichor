// Plug-in tests (plans/host-robustness.md, stage H2 items 1 to 5): PetrichorAudioProcessor and PetrichorAudioProcessorEditor
// driven the way a host drives them. A console app: on Linux run it under `xvfb-run -a` (the editor needs a display).
//
//   state       versioning, round trips, bad input                             (item 1)
//   hygiene     reset, latency, tail, block sizes, mono, the allocation counter (item 2)
//   midi        MidiBuffers through the processor, the on-screen keyboard       (item 3)
//   automation  parameters automated from the message thread, and through the UI's slider relays (item 4)
//   lifecycle   20 cycles of the editor in a window, resized, closed (item 5; run the Debug build for JUCE's leak
//               detector, under `xvfb-run -a -s "-screen 0 2560x1600x24"`)
//
// `PetrichorPluginTests <substr>` runs only the sections whose name contains the argument.

#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "Parameters.h"
#include "ClickMetric.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <functional>
#include <chrono>
#include <fstream>
#include <memory>
#include <new>
#include <optional>
#include <random>
#include <string>
#include <thread>
#if JUCE_LINUX
 #include <unistd.h>
#endif

#ifndef PETRICHOR_FIXTURE_DIR
 #define PETRICHOR_FIXTURE_DIR "Tests/fixtures"
#endif

//==============================================================================
// Allocation counter. Counts, on the armed thread only, every operator new (plain, array, aligned, nothrow) and, on
// glibc, every malloc / calloc / realloc / reallocarray / memalign / aligned_alloc / posix_memalign / valloc / pvalloc:
// the test binary defines them and forwards to glibc's __libc_* entry points, and an executable's definitions
// interpose for every caller (JUCE compiled into it, libstdc++, GTK). JUCE's HeapBlock, MidiBuffer and Array use
// malloc / realloc, so counting operator new alone could pass vacuously; runAllocationSelfCheck() proves the counter
// sees each kind. free stays glibc's (the same allocator). Not under AddressSanitizer, which owns these functions.
#if defined(__SANITIZE_ADDRESS__)
 #define PETRICHOR_ASAN 1
#elif defined(__has_feature)
 #if __has_feature(address_sanitizer)
  #define PETRICHOR_ASAN 1
 #endif
#endif
#if defined(__GLIBC__) && ! defined(PETRICHOR_ASAN)
 #define PETRICHOR_COUNT_MALLOC 1
 #include <cerrno>
 #include <cstdint>
 #include <malloc.h>
 #include <unistd.h>
extern "C"
{
void* __libc_malloc (std::size_t);
void* __libc_calloc (std::size_t, std::size_t);
void* __libc_realloc (void*, std::size_t);
void* __libc_memalign (std::size_t, std::size_t);
}
#else
 #define PETRICHOR_COUNT_MALLOC 0
#endif

namespace
{
// Constant-initialised thread_locals of the executable: local-exec TLS, safe to touch inside malloc.
thread_local bool tArmed = false;
thread_local long tAllocations = 0;

inline void noteAllocation() noexcept
{
    if (tArmed)
        ++tAllocations;
}

/** Counts the allocations of the calling thread while it lives (another thread's scope never sees them). */
struct AllocationScope
{
    AllocationScope() noexcept : start (tAllocations) { tArmed = true; }
    ~AllocationScope() { tArmed = false; }
    long count() const noexcept { return tAllocations - start; }
    AllocationScope (const AllocationScope&) = delete;
    AllocationScope& operator= (const AllocationScope&) = delete;
    const long start;
};

#if PETRICHOR_COUNT_MALLOC
void* rawMalloc (std::size_t n) noexcept                       { return __libc_malloc (n); }
void* rawAligned (std::size_t n, std::size_t align) noexcept   { return __libc_memalign (align, n); }
#elif ! defined(_WIN32)
void* rawMalloc (std::size_t n) noexcept                       { return std::malloc (n); }
void* rawAligned (std::size_t n, std::size_t align) noexcept
{
    void* p = nullptr;
    return posix_memalign (&p, std::max (align, sizeof (void*)), n) == 0 ? p : nullptr;
}
#else
void* rawMalloc (std::size_t n) noexcept                       { return std::malloc (n); }
#endif

void* countedNew (std::size_t n)
{
    noteAllocation();
    if (void* p = rawMalloc (n > 0 ? n : 1))
        return p;
    throw std::bad_alloc();
}

#if ! defined(_WIN32)
void* countedAlignedNew (std::size_t n, std::align_val_t a)
{
    noteAllocation();
    if (void* p = rawAligned (n > 0 ? n : 1, (std::size_t) a))
        return p;
    throw std::bad_alloc();
}
#endif
} // namespace

void* operator new (std::size_t n)                                     { return countedNew (n); }
void* operator new[] (std::size_t n)                                   { return countedNew (n); }
void* operator new (std::size_t n, const std::nothrow_t&) noexcept     { noteAllocation(); return rawMalloc (n > 0 ? n : 1); }
void* operator new[] (std::size_t n, const std::nothrow_t&) noexcept   { noteAllocation(); return rawMalloc (n > 0 ? n : 1); }
void operator delete (void* p) noexcept                                { std::free (p); }
void operator delete[] (void* p) noexcept                              { std::free (p); }
void operator delete (void* p, std::size_t) noexcept                   { std::free (p); }
void operator delete[] (void* p, std::size_t) noexcept                 { std::free (p); }
void operator delete (void* p, const std::nothrow_t&) noexcept         { std::free (p); }
void operator delete[] (void* p, const std::nothrow_t&) noexcept       { std::free (p); }
#if ! defined(_WIN32)
void* operator new (std::size_t n, std::align_val_t a)                 { return countedAlignedNew (n, a); }
void* operator new[] (std::size_t n, std::align_val_t a)               { return countedAlignedNew (n, a); }
void* operator new (std::size_t n, std::align_val_t a, const std::nothrow_t&) noexcept
{
    noteAllocation();
    return rawAligned (n > 0 ? n : 1, (std::size_t) a);
}
void* operator new[] (std::size_t n, std::align_val_t a, const std::nothrow_t&) noexcept
{
    noteAllocation();
    return rawAligned (n > 0 ? n : 1, (std::size_t) a);
}
void operator delete (void* p, std::align_val_t) noexcept                          { std::free (p); }
void operator delete[] (void* p, std::align_val_t) noexcept                        { std::free (p); }
void operator delete (void* p, std::size_t, std::align_val_t) noexcept             { std::free (p); }
void operator delete[] (void* p, std::size_t, std::align_val_t) noexcept           { std::free (p); }
void operator delete (void* p, std::align_val_t, const std::nothrow_t&) noexcept   { std::free (p); }
void operator delete[] (void* p, std::align_val_t, const std::nothrow_t&) noexcept { std::free (p); }
#endif

#if PETRICHOR_COUNT_MALLOC
extern "C"
{
void* malloc (std::size_t n) noexcept                          { noteAllocation(); return __libc_malloc (n); }
void* calloc (std::size_t n, std::size_t size) noexcept        { noteAllocation(); return __libc_calloc (n, size); }
void* realloc (void* p, std::size_t n) noexcept                { noteAllocation(); return __libc_realloc (p, n); }
void* reallocarray (void* p, std::size_t n, std::size_t size) noexcept
{
    noteAllocation();
    if (size != 0 && n > SIZE_MAX / size)
    {
        errno = ENOMEM;
        return nullptr;
    }
    return __libc_realloc (p, n * size);
}
void* memalign (std::size_t align, std::size_t n) noexcept      { noteAllocation(); return __libc_memalign (align, n); }
void* aligned_alloc (std::size_t align, std::size_t n) noexcept { noteAllocation(); return __libc_memalign (align, n); }
int posix_memalign (void** out, std::size_t align, std::size_t n) noexcept
{
    noteAllocation();
    if (align < sizeof (void*) || (align & (align - 1)) != 0)
        return EINVAL;
    void* p = __libc_memalign (align, n);
    if (p == nullptr)
        return ENOMEM;
    *out = p;
    return 0;
}
void* valloc (std::size_t n) noexcept                          { noteAllocation(); return __libc_memalign ((std::size_t) sysconf (_SC_PAGESIZE), n); }
void* pvalloc (std::size_t n) noexcept
{
    noteAllocation();
    const auto page = (std::size_t) sysconf (_SC_PAGESIZE);
    return __libc_memalign (page, (n + page - 1) / page * page);
}
}
#endif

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
    the order given for equal positions) as MidiBuffers with block-relative positions. `beforeBlock` (if given) is
    called with each block's first sample before its processBlock. `firstBlock` (if > 0) is the first block's length,
    as a host that starts with a partial block. */
Output renderProcessor (Proc& p, int numSamples, int blockSize, const std::vector<Event>& events,
                        const std::function<void (int)>& beforeBlock = nullptr, int firstBlock = 0)
{
    Output out;
    out.l.assign ((size_t) numSamples, 0.0f);
    out.r.assign ((size_t) numSamples, 0.0f);
    const bool mono = p.getTotalNumOutputChannels() == 1;
    juce::AudioBuffer<float> buffer (mono ? 1 : 2, blockSize);
    juce::MidiBuffer midi;
    midi.ensureSize (1 << 16);
    for (int start = 0, n = 0; start < numSamples; start += n)
    {
        n = std::min (start == 0 && firstBlock > 0 ? firstBlock : blockSize, numSamples - start);
        midi.clear();
        for (const auto& e : events)
            if (e.sample >= start && e.sample < start + n)
                midi.addEvent (e.message, e.sample - start);
        buffer.setSize (buffer.getNumChannels(), n, false, false, true);
        buffer.clear();
        if (beforeBlock)
            beforeBlock (start);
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
// The allocation counter's self-check: each kind of allocation counts inside a scope, and only on the armed thread.
// Without it every "0 allocations" check could pass vacuously. Run at the start of each section that counts.
void* volatile gSink = nullptr; // escapes the self-check's allocations so the optimiser cannot remove them

void runAllocationSelfCheck (const char* section)
{
    long vectorGrowth = 0, midiGrowth = 0, plainMalloc = 0, otherThread = -1;
    {
        std::vector<int> v;
        AllocationScope scope;
        for (int i = 0; i < 100; ++i)
            v.push_back (i);
        gSink = v.data();
        vectorGrowth = scope.count();
    }
    {
        juce::MidiBuffer mb;
        AllocationScope scope;
        for (int i = 0; i < 64; ++i)
            mb.addEvent (on (1, 60, 100), i); // MidiBuffer's Array grows through HeapBlock: malloc / realloc
        gSink = &mb;
        midiGrowth = mb.getNumEvents() == 64 ? scope.count() : -1;
    }
    {
        AllocationScope scope;
        void* volatile p = std::malloc (64);
        plainMalloc = scope.count();
        std::free (p);
    }
    {
        // Another thread allocates (new and malloc) while this one is armed: not counted here.
        std::atomic<int> stage { 0 };
        std::thread t ([&stage]
        {
            while (stage.load() == 0)
                std::this_thread::yield();
            std::vector<int> w (1000, 1);
            gSink = w.data();
            void* volatile q = std::malloc (100);
            std::free (q);
            stage = 2;
        });
        {
            AllocationScope scope;
            stage = 1;
            while (stage.load() != 2)
                std::this_thread::yield();
            otherThread = scope.count();
        }
        t.join();
    }
    std::printf ("  allocation counter (%s): vector growth %ld, MidiBuffer::addEvent growth %ld, malloc %ld, another thread %ld%s\n",
                 section, vectorGrowth, midiGrowth, plainMalloc, otherThread,
                 PETRICHOR_COUNT_MALLOC ? "" : " (malloc not interposed on this platform: only operator new is counted)");
    CHECK (vectorGrowth > 0, "%s: the counter sees a std::vector growth (%ld)", section, vectorGrowth);
    CHECK (otherThread == 0, "%s: the counter counts the armed thread only (%ld from another thread)", section, otherThread);
   #if PETRICHOR_COUNT_MALLOC
    CHECK (midiGrowth > 0, "%s: the counter sees a MidiBuffer::addEvent growth (%ld)", section, midiGrowth);
    CHECK (plainMalloc > 0, "%s: the counter sees a malloc (%ld)", section, plainMalloc);
   #endif
}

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
/** The v1 fixture's values (Tests/fixtures/state_v1.bin, saved by stateVersion 1's processor): fmod (0.531 + 0.217 i, 1). */
float fixtureV1Normalised (size_t i) { return std::fmod (0.531f + 0.217f * (float) i, 1.0f); }
/** The v2 fixture's values (Tests/fixtures/state_v2.bin, saved by stateVersion 2's processor): fmod (0.613 + 0.191 i, 1). */
float fixtureV2Normalised (size_t i) { return std::fmod (0.613f + 0.191f * (float) i, 1.0f); }

/** The parameters the v0 and v1 fixtures hold: every id before storm_follow (added in v2, appended last), so an id's
    index among them is its index in all(). */
constexpr size_t kLegacyParams = 27;
size_t legacyIndex (const char* id)
{
    for (size_t i = 0; i < kLegacyParams; ++i)
        if (std::strcmp (all()[i].id, id) == 0)
            return i;
    return (size_t) -1;
}

void runState()
{
    std::printf ("State\n");

    // 28 parameters at seeded random values (and the extremes) round-trip to 1e-6 (normalised).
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
        CHECK (all().size() == 28, "28 parameters (%zu)", all().size());
        CHECK (std::strcmp (all().back().id, "storm_follow") == 0 && legacyIndex ("master") == 26,
               "storm_follow is appended last: the 27 earlier ids keep their index");
        CHECK (worst <= 1.0e-6, "round-trip error %.2e", worst);
    }

    // Audio Unit order: JUCE sorts AU parameters by version hint, then by a hash of the id, so a parameter added later
    // with hint 1 would sit among the original 27 and shift their indices in Logic and GarageBand. The 27 original ids
    // keep hint 1; storm_follow (arrived in state v2) takes 2 and so sorts after them.
    {
        Proc p;
        int hint1 = 0, hint2 = 0, other = 0;
        for (auto* param : p.getParameters())
        {
            const auto* withId = dynamic_cast<const juce::AudioProcessorParameterWithID*> (param);
            CHECK (withId != nullptr, "every parameter has an id");
            if (withId == nullptr)
                continue;
            const bool follow = withId->paramID == "storm_follow";
            const int hint = param->getVersionHint();
            CHECK (hint == (follow ? 2 : 1), "%s: version hint %d (want %d)", withId->paramID.toRawUTF8(), hint, follow ? 2 : 1);
            (hint == 1 ? hint1 : hint == 2 ? hint2 : other)++;
        }
        CHECK (hint1 == 27 && hint2 == 1 && other == 0, "27 parameters at hint 1, storm_follow at 2 (%d, %d, %d)", hint1, hint2, other);
        std::printf ("  version hints: %d at 1, %d at 2\n", hint1, hint2);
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
            CHECK (xml->getIntAttribute ("stateVersion", -1) == 2 && Proc::kStateVersion == 2, "stateVersion 2 (%d)", xml->getIntAttribute ("stateVersion", -1));
            CHECK (xml->getStringAttribute ("pluginVersion").isNotEmpty(), "pluginVersion present (\"%s\")", xml->getStringAttribute ("pluginVersion").toRawUTF8());
            int params = 0;
            for (auto* c : xml->getChildIterator())
                params += c->hasTagName ("PARAM") ? 1 : 0;
            CHECK (params == 28, "28 PARAM children (%d)", params);
            std::printf ("  state: stateVersion %d, pluginVersion %s, %d params\n", xml->getIntAttribute ("stateVersion"),
                         xml->getStringAttribute ("pluginVersion").toRawUTF8(), params);
        }
        CHECK (std::abs (getPlain (p, "storm_follow") - 0.5f) < 1.0e-6f, "a fresh instance: storm_follow 0.5 (%.4f)", getPlain (p, "storm_follow"));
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
        for (size_t i = 0; i < kLegacyParams; ++i)
            worst = std::max (worst, (double) std::abs (getNormalised (p, all()[i].id) - fixtureNormalised (i)));
        std::printf ("  v0 fixture: all 27 ids loaded, worst error %.2e; storm_follow %.3f\n", worst, getPlain (p, "storm_follow"));
        CHECK (worst <= 1.0e-6, "v0 loads (worst %.2e)", worst);
        CHECK (std::abs (getPlain (p, "storm_follow")) < 1.0e-7f, "a v0 state loads storm_follow 0 (%.4f)", getPlain (p, "storm_follow"));
        // ... and saves as v2.
        juce::MemoryBlock mb;
        p.getStateInformation (mb);
        auto saved = juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
        CHECK (saved != nullptr && saved->getIntAttribute ("stateVersion") == 2, "a v0 state is saved as v2");
    }

    // v1: the fixture saved by this format's processor (H1e). PETRICHOR_WRITE_STATE_V1=<path> writes it (once, when the
    // format is new; a later format keeps this file as it is and adds its own).
    if (const char* out = std::getenv ("PETRICHOR_WRITE_STATE_V1"))
    {
        Proc p;
        for (size_t i = 0; i < all().size(); ++i)
            p.apvts.getParameter (all()[i].id)->setValueNotifyingHost (fixtureV1Normalised (i));
        juce::MemoryBlock mb;
        p.getStateInformation (mb);
        CHECK (juce::File (out).replaceWithData (mb.getData(), mb.getSize()), "wrote %s", out);
    }
    const auto v1Fixture = loadFixture ("state_v1.bin");
    CHECK (v1Fixture.getSize() > 0, "Tests/fixtures/state_v1.bin is present");
    {
        auto xml = juce::AudioProcessor::getXmlFromBinary (v1Fixture.getData(), (int) v1Fixture.getSize());
        CHECK (xml != nullptr && xml->getIntAttribute ("stateVersion", -1) == 1, "the v1 fixture says stateVersion 1");
        Proc p;
        setParam (p, "storm_follow", 0.7f);   // the processor held another value before loading
        p.setStateInformation (v1Fixture.getData(), (int) v1Fixture.getSize());
        double worst = 0.0;
        for (size_t i = 0; i < kLegacyParams; ++i)
            worst = std::max (worst, (double) std::abs (getNormalised (p, all()[i].id) - fixtureV1Normalised (i)));
        std::printf ("  v1 fixture: all 27 ids loaded, worst error %.2e; storm_follow %.3f\n", worst, getPlain (p, "storm_follow"));
        CHECK (worst <= 1.0e-6, "v1 loads (worst %.2e)", worst);
        CHECK (std::abs (getPlain (p, "storm_follow")) < 1.0e-7f, "a v1 state loads storm_follow 0 (%.4f)", getPlain (p, "storm_follow"));
        // ... and saves the same values again.
        juce::MemoryBlock mb;
        p.getStateInformation (mb);
        Proc q;
        q.setStateInformation (mb.getData(), (int) mb.getSize());
        double again = 0.0;
        for (size_t i = 0; i < kLegacyParams; ++i)
            again = std::max (again, (double) std::abs (getNormalised (q, all()[i].id) - fixtureV1Normalised (i)));
        CHECK (again <= 1.0e-6 && std::abs (getPlain (q, "storm_follow")) < 1.0e-7f, "v1 saves and loads again (worst %.2e)", again);
    }

    // v2: the fixture saved by this format's processor (S1). PETRICHOR_WRITE_STATE_V2=<path> writes it (once).
    if (const char* out = std::getenv ("PETRICHOR_WRITE_STATE_V2"))
    {
        Proc p;
        for (size_t i = 0; i < all().size(); ++i)
            p.apvts.getParameter (all()[i].id)->setValueNotifyingHost (fixtureV2Normalised (i));
        juce::MemoryBlock mb;
        p.getStateInformation (mb);
        CHECK (juce::File (out).replaceWithData (mb.getData(), mb.getSize()), "wrote %s", out);
    }
    const auto v2Fixture = loadFixture ("state_v2.bin");
    CHECK (v2Fixture.getSize() > 0, "Tests/fixtures/state_v2.bin is present");
    {
        auto xml = juce::AudioProcessor::getXmlFromBinary (v2Fixture.getData(), (int) v2Fixture.getSize());
        CHECK (xml != nullptr && xml->getIntAttribute ("stateVersion", -1) == 2, "the v2 fixture says stateVersion 2");
        Proc p;
        p.setStateInformation (v2Fixture.getData(), (int) v2Fixture.getSize());
        double worst = 0.0;
        for (size_t i = 0; i < all().size(); ++i)
            worst = std::max (worst, (double) std::abs (getNormalised (p, all()[i].id) - fixtureV2Normalised (i)));
        std::printf ("  v2 fixture: all 28 ids loaded, worst error %.2e\n", worst);
        CHECK (worst <= 1.0e-6, "v2 loads (worst %.2e)", worst);
        juce::MemoryBlock mb;
        p.getStateInformation (mb);
        Proc q;
        q.setStateInformation (mb.getData(), (int) mb.getSize());
        double again = 0.0;
        for (size_t i = 0; i < all().size(); ++i)
            again = std::max (again, (double) std::abs (getNormalised (q, all()[i].id) - fixtureV2Normalised (i)));
        CHECK (again <= 1.0e-6, "v2 saves and loads again (worst %.2e)", again);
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
        for (size_t i = 0; i < kLegacyParams; ++i)
            worst = std::max (worst, (double) std::abs (getNormalised (p, all()[i].id) - fixtureNormalised (i)));
        CHECK (worst <= 1.0e-6, "v99 loads the ids it knows (worst %.2e)", worst);
        // A newer state without storm_follow: the id is missing, so its default (not the legacy 0).
        CHECK (std::abs (getPlain (p, "storm_follow") - 0.5f) < 1.0e-6f, "v99 without storm_follow loads its default (%.4f)",
               getPlain (p, "storm_follow"));
        std::printf ("  v99 with an unknown id: known ids loaded, worst error %.2e\n", worst);
        // Garbage version numbers are treated as v0 and still load.
        for (const char* odd : { "abc", "-3", "0", "" })
        {
            const auto s = makeState ([odd] (juce::XmlElement& x) { x.setAttribute ("stateVersion", odd); }, v0);
            Proc q;
            q.setStateInformation (s.getData(), (int) s.getSize());
            CHECK (std::abs (getNormalised (q, "master") - fixtureNormalised (legacyIndex ("master"))) <= 1.0e-6, "stateVersion \"%s\" loads", odd);
            CHECK (std::abs (getPlain (q, "storm_follow")) < 1.0e-7f, "stateVersion \"%s\" is v0: storm_follow 0 (%.4f)", odd, getPlain (q, "storm_follow"));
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
        CHECK (std::abs (getNormalised (p, "master") - fixtureNormalised (legacyIndex ("master"))) <= 1.0e-6, "the other ids load");
        // A PARAM with no value attribute is a missing id too.
        const auto noValue = makeState ([] (juce::XmlElement& x) { findParam (x, "resonance")->removeAttribute ("value"); }, v0);
        Proc q;
        setParam (q, "resonance", 0.9f);
        q.setStateInformation (noValue.getData(), (int) noValue.getSize());
        CHECK (std::abs (getPlain (q, "resonance") - 0.5f) < 1.0e-5f, "a PARAM without a value is a missing id (%.4f)", getPlain (q, "resonance"));
    }

    // NaN, inf and text go to the default; out of range is clamped. The base is a v2 state with every PARAM (a fresh
    // processor's), so every id of this build is checked against its own default.
    {
        const auto& specs = all();
        juce::MemoryBlock current;
        Proc().getStateInformation (current);
        auto withValue = [&] (const char* id, const char* text)
        {
            const auto s = makeState ([=] (juce::XmlElement& x) { findParam (x, id)->setAttribute ("value", text); }, current);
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
        // A v0 state with a storm_follow that is not a number: the v0 starting value, 0.
        const auto v0Nan = makeState ([] (juce::XmlElement& x)
        {
            auto* child = x.createNewChildElement ("PARAM");
            child->setAttribute ("id", "storm_follow");
            child->setAttribute ("value", "nan");
        }, v0);
        Proc q;
        q.setStateInformation (v0Nan.getData(), (int) v0Nan.getSize());
        CHECK (std::abs (getPlain (q, "storm_follow")) < 1.0e-7f, "a v0 state's storm_follow \"nan\" loads 0 (%.4f)", getPlain (q, "storm_follow"));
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
    runAllocationSelfCheck ("hygiene");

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
            CHECK (a.p.queueUiNoteOn (64, 89), "the UI key is queued");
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

void runUiKeyboard();

void runMidi()
{
    std::printf ("MIDI through the processor\n");
    runAllocationSelfCheck ("midi");

    // A block with host MIDI, in a buffer the host sized for its own events, plus pending notes of the on-screen
    // keyboard: no allocation (and no lock the message thread can hold) on the audio thread.
    {
        Host h (true);
        juce::AudioBuffer<float> blk (2, 512);
        long allocs = 0;
        int blocks = 0;
        for (int round = 0; round < 20; ++round)
        {
            juce::MidiBuffer host;
            host.addEvent (on (1, 30 + round, 90), 0);
            host.addEvent (cc (1, 64, round % 2 ? 127 : 0), 100);
            host.addEvent (on (1, 70 + round, 80), 300);
            for (int k = 0; k < 16; ++k)
                h.p.queueUiNoteOn (40 + k, 89);
            blk.clear();
            {
                AllocationScope scope;
                h.p.processBlock (blk, host);
                allocs += scope.count();
            }
            ++blocks;
            juce::MidiBuffer host2;
            host2.addEvent (off (1, 30 + round), 10);
            for (int k = 0; k < 16; ++k)
                h.p.queueUiNoteOff (40 + k);
            blk.clear();
            {
                AllocationScope scope;
                h.p.processBlock (blk, host2);
                allocs += scope.count();
            }
            ++blocks;
        }
        std::printf ("  host MIDI + 16 pending UI notes per block, %d blocks: %ld allocations on the audio thread\n", blocks, allocs);
        CHECK (allocs == 0, "host MIDI + pending UI notes: %ld allocations in %d blocks", allocs, blocks);
    }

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

        // CC120 does not touch the weather: against a control with the same notes and no CC120, the storm the playing
        // raised (telemetry wind speed and rain rate) is the same over the 2 s after it.
        {
            std::vector<Event> noCc;
            for (const auto& e : ev)
                if (e.sample != t0)
                    noCc.push_back (e);
            Host f (true), c (true);
            renderProcessor (f.p, t0 + samples (0.1), 512, ev);
            renderProcessor (c.p, t0 + samples (0.1), 512, noCc);
            auto bitEqual = [] (float x, float y) { return std::memcmp (&x, &y, sizeof x) == 0; };
            int steps = 0, equal = 0;
            for (int k = 0; k < 8; ++k)
            {
                renderProcessor (f.p, samples (0.25), 512, {});
                renderProcessor (c.p, samples (0.25), 512, {});
                ++steps;
                equal += (bitEqual (f.p.getTelemetry().windSpeed.load(), c.p.getTelemetry().windSpeed.load())
                          && bitEqual (f.p.getTelemetry().rainRate.load(), c.p.getTelemetry().rainRate.load())) ? 1 : 0;
            }
            CHECK (c.p.getTelemetry().rainRate.load() > 8.0f, "the control's playing raised the rain (%.1f mm/h, wind %.2f m/s)",
                   c.p.getTelemetry().rainRate.load(), c.p.getTelemetry().windSpeed.load());
            CHECK (equal == steps, "CC120 leaves the raised weather as it is: %d of %d telemetry readings equal to a control without it",
                   equal, steps);
            std::printf ("  CC120: wind %.2f m/s, rain %.1f mm/h 2 s later; %d of %d readings equal to a control without CC120\n",
                         f.p.getTelemetry().windSpeed.load(), f.p.getTelemetry().rainRate.load(), equal, steps);
        }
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

    // The on-screen keyboard (H2b, finding B): UI notes come from a lock-free queue, at sample 0 after the host's events
    // there, as channel-1 notes. (H2a fed MidiKeyboardState, whose processNextMidiBuffer injected them into the host's
    // buffer at the same place for one note; several notes in a block it spread over the block by their arrival in ms.)
    runUiKeyboard();
}

//==============================================================================
// The editor in a test, shown the way a host shows it
//==============================================================================

#if JUCE_LINUX
juce::JUCEApplicationBase* noApplication() { return nullptr; }
#endif

/** Deletes an editor the way a host (and every JUCE wrapper) does: editorBeingDeleted first, so the processor no
    longer holds it as its active editor. */
struct EditorCloser
{
    void operator() (PetrichorAudioProcessorEditor* editor) const
    {
        if (editor == nullptr)
            return;
        editor->processor.editorBeingDeleted (editor);
        delete editor;
    }
};
using EditorPtr = std::unique_ptr<PetrichorAudioProcessorEditor, EditorCloser>;

/** Creates the editor through createEditorIfNeeded, as a host does. On Linux JUCE starts the editor's WebKit helper with
    fork + execv of this binary (`--juce-gtkwebkitfork-child`, handled in main) only when isStandaloneApp(), as in the
    Standalone format (the VST3 execs JUCE's helper, which runs the same entry point); a console app would fork a
    multithreaded process and run GTK in it without exec (JUCE asserts there), which no shipped format does. So
    isStandaloneApp() is made true while the editor is constructed, and only then. */
EditorPtr makeEditor (Proc& p)
{
   #if JUCE_LINUX
    const auto previous = juce::JUCEApplicationBase::createInstance;
    juce::JUCEApplicationBase::createInstance = &noApplication;
   #endif
    EditorPtr editor (dynamic_cast<PetrichorAudioProcessorEditor*> (p.createEditorIfNeeded()));
   #if JUCE_LINUX
    juce::JUCEApplicationBase::createInstance = previous;
   #endif
    return editor;
}

/** A host's plug-in window: a DocumentWindow on the desktop holding the editor (not owned), sized to it. */
struct EditorWindow final : juce::DocumentWindow
{
    explicit EditorWindow (juce::Component& editor)
        : DocumentWindow ("Petrichor Piano", juce::Colours::black, 0, true)
    {
        setContentNonOwned (&editor, true);
        setTopLeftPosition (10, 10);
        setVisible (true);
    }
    void closeButtonPressed() override {}
};

void pump (int milliseconds) { juce::MessageManager::getInstance()->runDispatchLoopUntil (milliseconds); }

template <typename Predicate>
bool waitUntil (Predicate&& done, int timeoutMs)
{
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
    while (! done())
    {
        if (juce::Time::getMillisecondCounter() > end)
            return false;
        pump (5);
    }
    return true;
}

juce::WebBrowserComponent* findWebView (juce::Component& c)
{
    if (auto* web = dynamic_cast<juce::WebBrowserComponent*> (&c))
        return web;
    for (auto* child : c.getChildren())
        if (auto* web = findWebView (*child))
            return web;
    return nullptr;
}

/** Runs `script` in the page; its result as text ("timeout" or "error: ..." otherwise). Pumps messages meanwhile. */
juce::String evaluate (juce::WebBrowserComponent& web, const juce::String& script, int timeoutMs)
{
    auto result = std::make_shared<std::optional<juce::String>>();
    web.evaluateJavascript (script, [result] (juce::WebBrowserComponent::EvaluationResult r)
    {
        if (const auto* value = r.getResult())
            *result = value->toString();
        else if (const auto* error = r.getError())
            *result = "error: " + error->message;
        else
            *result = juce::String ("error");
    });
    waitUntil ([&result] { return result->has_value(); }, timeoutMs);
    return result->value_or ("timeout");
}

/** The page is the UI: loaded, the JUCE backend injected, and React mounted into #root. */
bool waitForPage (juce::WebBrowserComponent& web, int timeoutMs)
{
    const juce::String script = "(typeof window.__JUCE__ === 'object' && window.__JUCE__.backend && document.readyState === 'complete'"
                                " && document.getElementById('root') && document.getElementById('root').childElementCount > 0)"
                                " ? 'ready' : 'waiting'";
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
    while (juce::Time::getMillisecondCounter() < end)
    {
        if (evaluate (web, script, 2000) == "ready")
            return true;
        pump (100);
    }
    return false;
}

//==============================================================================
// The on-screen keyboard (finding B of the H2a review)
//==============================================================================

void runUiKeyboard()
{
    // One UI note is a channel-1 note-on at the block's start; its note-off a note-off there.
    {
        Host a, b;
        CHECK (a.p.queueUiNoteOn (60, 102), "a UI note-on is queued");
        const auto viaUi = renderProcessor (a.p, samples (0.5), 512, {});
        const auto viaMidi = renderProcessor (b.p, samples (0.5), 512, { { 0, on (1, 60, 102) } });
        CHECK (viaUi.same (viaMidi), "a UI note-on is a MIDI note-on at the block's start");
        CHECK (a.p.isUiKeyDown (60), "the UI key is held");
        CHECK (a.p.queueUiNoteOff (60), "its note-off is queued");
        const auto k2 = renderProcessor (a.p, samples (0.5), 512, {});
        const auto m2 = renderProcessor (b.p, samples (0.5), 512, { { 0, off (1, 60) } });
        CHECK (k2.same (m2), "a UI note-off is a MIDI note-off at the block's start");
        CHECK (! a.p.isUiKeyDown (60), "the UI key is up");
        CHECK (! a.p.queueUiNoteOff (60) && ! a.p.queueUiNoteOff (61), "a key the keyboard does not hold has nothing to release");
    }

    // Eight UI notes read in one block raise the storm like eight MIDI notes at its sample 0 (Storm Follow at its default):
    // the telemetry wind speed and rain rate rise against a control without notes, and the render is bit-identical.
    {
        Host ui (true), midi (true), control (true);
        std::vector<Event> eight;
        for (int k = 0; k < 8; ++k)
        {
            CHECK (ui.p.queueUiNoteOn (48 + 4 * k, 100), "a UI note is queued");
            eight.push_back ({ 0, on (1, 48 + 4 * k, 100) });
        }
        const auto viaUi = renderProcessor (ui.p, samples (0.6), 512, {});
        const auto viaMidi = renderProcessor (midi.p, samples (0.6), 512, eight);
        renderProcessor (control.p, samples (0.6), 512, {});
        const float uiWind = ui.p.getTelemetry().windSpeed.load(), uiRain = ui.p.getTelemetry().rainRate.load();
        const float ctlWind = control.p.getTelemetry().windSpeed.load(), ctlRain = control.p.getTelemetry().rainRate.load();
        std::printf ("  eight UI notes (V100): wind %.2f m/s, rain %.1f mm/h at 0.6 s, against %.2f m/s and %.1f mm/h without notes\n",
                     uiWind, uiRain, ctlWind, ctlRain);
        CHECK (uiWind > ctlWind * 1.1f && uiRain > ctlRain * 2.0f, "eight UI notes raise the storm (wind %.2f against %.2f m/s, rain %.1f against %.1f mm/h)",
               uiWind, ctlWind, uiRain, ctlRain);
        CHECK (viaUi.same (viaMidi), "eight UI notes render bit-identically to eight MIDI notes at the block's sample 0 (diff %.2e)", viaUi.maxDiff (viaMidi));
        const float midiWind = midi.p.getTelemetry().windSpeed.load();
        CHECK (std::memcmp (&uiWind, &midiWind, sizeof (float)) == 0, "and the same wind speed (%.4f against %.4f)", uiWind, midiWind);
    }

    // The order at sample 0: the host's events there first, then the UI's notes in theirs; later host events stay put.
    {
        Host a, b;
        a.p.queueUiNoteOn (60, 100);
        a.p.queueUiNoteOn (64, 90);
        a.p.queueUiNoteOff (60);
        a.p.queueUiNoteOn (67, 80);
        const std::vector<Event> host { { 0, off (1, 64) }, { 0, cc (1, 64, 127) }, { 100, on (1, 72, 70) }, { 300, off (1, 67) } };
        const std::vector<Event> expected { { 0, off (1, 64) }, { 0, cc (1, 64, 127) }, { 0, on (1, 60, 100) }, { 0, on (1, 64, 90) },
                                            { 0, off (1, 60) }, { 0, on (1, 67, 80) }, { 100, on (1, 72, 70) }, { 300, off (1, 67) } };
        const auto x = renderProcessor (a.p, samples (1.0), 512, host);
        const auto y = renderProcessor (b.p, samples (1.0), 512, expected);
        CHECK (x.same (y), "UI notes land at sample 0 after the host's events there, in their order (diff %.2e)", x.maxDiff (y));
        Host c, d;
        c.p.queueUiNoteOn (60, 100);
        const auto u = renderProcessor (c.p, samples (0.5), 512, { { 100, on (1, 64, 90) } });
        const auto v = renderProcessor (d.p, samples (0.5), 512, { { 0, on (1, 60, 100) }, { 100, on (1, 64, 90) } });
        CHECK (u.same (v), "UI notes come before a host event later in the block");
    }

    // A block of 0 samples, and a block with no channels, read the queue and the host's MIDI: nothing is lost.
    {
        Host a;
        a.p.queueUiNoteOn (60, 100);
        juce::AudioBuffer<float> zero (2, 0);
        juce::MidiBuffer none;
        a.p.processBlock (zero, none);
        CHECK (a.p.getTelemetry().strikeCount.load() == 1, "a 0-sample block plays the queued UI note (%u strikes)", a.p.getTelemetry().strikeCount.load());
        Host b;
        b.p.queueUiNoteOn (60, 100);
        juce::AudioBuffer<float> noChannels (0, 64);
        juce::MidiBuffer m;
        m.addEvent (on (1, 62, 90), 10);
        b.p.processBlock (noChannels, m);
        CHECK (b.p.getTelemetry().strikeCount.load() == 2, "a block with no channels handles its MIDI and the UI's notes (%u strikes)",
               b.p.getTelemetry().strikeCount.load());
    }

    // The reserve: with the queue full of note-ons, every held key's note-off still fits.
    {
        Host h;
        int accepted = 0;
        for (int i = 0; i < 2000; ++i)
            accepted += h.p.queueUiNoteOn (i % 128, 100) ? 1 : 0;
        const int expectedOn = UiNoteQueue::kCapacity - 1 - UiNoteQueue::kNoteOffReserve;
        CHECK (accepted == expectedOn, "note-ons stop at the reserve: %d accepted (expected %d)", accepted, expectedOn);
        CHECK (! h.p.queueUiNoteOn (5, 100), "a queue full up to the reserve refuses a note-on");
        int released = 0;
        for (int k = 0; k < 128; ++k)
            released += h.p.queueUiNoteOff (k) ? 1 : 0;
        CHECK (released == 128, "every held key's note-off fits (%d of 128)", released);
        juce::AudioBuffer<float> blk (2, 512);
        juce::MidiBuffer none;
        blk.clear();
        long allocs = 0;
        {
            AllocationScope scope;
            h.p.processBlock (blk, none);
            allocs = scope.count();
        }
        CHECK (allocs == 0, "reading 1023 queued UI notes: %ld allocations", allocs);
        CHECK ((int) h.p.getTelemetry().strikeCount.load() == expectedOn, "all %d note-ons were played (%u strikes)", expectedOn,
               h.p.getTelemetry().strikeCount.load());
        CHECK (h.p.queueUiNoteOn (60, 100) && h.p.queueUiNoteOff (60), "the queue has room again after the block");
        int idleAt = -1;
        bool finite = true;
        for (int s = 1; s <= 40 && idleAt < 0; ++s)
        {
            const auto o = renderProcessor (h.p, samples (1.0), 512, {});
            finite = finite && o.finite() && o.peak() <= 1.0f;
            if (h.p.getTelemetry().activeVoices.load() == 0)
                idleAt = s;
        }
        CHECK (finite, "the burst stays finite and within 1");
        CHECK (idleAt > 0, "every released UI key goes quiet: no stuck note (idle at %d s)", idleAt);
        std::printf ("  UI queue: %d note-ons accepted up to the reserve, 128 note-offs still fit, idle %d s after\n", accepted, idleAt);
    }

    // A note-on that waited more than 500 ms (the host was not processing) is dropped; its note-off is delivered; a
    // fresh note plays. prepareToPlay discards what is queued.
    {
        Host h;
        CHECK (h.p.queueUiNoteOn (60, 100) && h.p.queueUiNoteOn (62, 100) && h.p.queueUiNoteOff (62), "queued");
        std::this_thread::sleep_for (std::chrono::milliseconds (UiNoteQueue::kStaleMilliseconds + 150));
        const auto o = renderProcessor (h.p, samples (0.3), 512, {});
        CHECK (h.p.getTelemetry().strikeCount.load() == 0 && o.zeroBetween (0, o.l.size()), "stale UI note-ons are dropped (%u strikes)",
               h.p.getTelemetry().strikeCount.load());
        CHECK (h.p.isUiKeyDown (60) && h.p.queueUiNoteOff (60), "the keyboard still holds the key and releases it");
        renderProcessor (h.p, samples (0.1), 512, {});
        CHECK (h.p.queueUiNoteOn (61, 100), "queued");
        const auto fresh = renderProcessor (h.p, samples (0.3), 512, {});
        CHECK (h.p.getTelemetry().strikeCount.load() == 1 && fresh.levelDb (kFs, 0.1, 0.3) > -60.0, "a fresh UI note plays");

        Host g;
        g.p.queueUiNoteOn (60, 100);
        g.p.prepareToPlay (kFs, 512);
        const auto afterPrepare = renderProcessor (g.p, samples (0.2), 512, {});
        CHECK (afterPrepare.zeroBetween (0, afterPrepare.l.size()) && g.p.getTelemetry().strikeCount.load() == 0,
               "prepareToPlay discards queued UI notes");
    }

    // H1e: the note-off of a UI note-on that was dropped (stale, or discarded by prepareToPlay) is not delivered: it
    // would release a host note held on the same key. The host's note sounds on exactly as with no UI notes at all.
    for (int way = 0; way < 2; ++way)
    {
        Host a, b;
        const auto hostOn = renderProcessor (a.p, samples (0.1), 512, { { 0, on (1, 60, 100) } });
        renderProcessor (b.p, samples (0.1), 512, { { 0, on (1, 60, 100) } });
        CHECK (a.p.queueUiNoteOn (60, 90), "queued");
        if (way == 0)
            std::this_thread::sleep_for (std::chrono::milliseconds (UiNoteQueue::kStaleMilliseconds + 150));
        else
        {
            a.p.prepareToPlay (kFs, 512);   // (b is prepared again too: prepareToPlay clears the engine)
            b.p.prepareToPlay (kFs, 512);
            renderProcessor (a.p, samples (0.1), 512, { { 0, on (1, 60, 100) } });
            renderProcessor (b.p, samples (0.1), 512, { { 0, on (1, 60, 100) } });
        }
        const auto x0 = renderProcessor (a.p, samples (0.1), 512, {});
        CHECK (a.p.queueUiNoteOff (60), "the keyboard releases its key");
        const auto x = renderProcessor (a.p, samples (1.0), 512, {});
        const auto y0 = renderProcessor (b.p, samples (0.1), 512, {});
        const auto y = renderProcessor (b.p, samples (1.0), 512, {});
        CHECK (x0.same (y0) && x.same (y) && a.p.getTelemetry().activeVoices.load() == 1,
               "%s: the UI's note-off leaves the host's note on key 60 sounding (max diff %.3g, %d voices, %.1f dB)",
               way == 0 ? "a stale UI note-on" : "a UI note-on discarded by prepareToPlay", x.maxDiff (y),
               a.p.getTelemetry().activeVoices.load(), x.levelDb (kFs, 0.8, 1.0));
        (void) hostOn;
    }

    // Two pointers on one key: the first note-on plays, the second goes stale (the host stalled), then the keyboard's
    // one note-off. The note that played must still be released: the render equals a single UI note-on and note-off.
    {
        Host a, b;
        CHECK (a.p.queueUiNoteOn (60, 100) && b.p.queueUiNoteOn (60, 100), "queued");
        const auto a0 = renderProcessor (a.p, samples (0.1), 512, {});
        const auto b0 = renderProcessor (b.p, samples (0.1), 512, {});
        CHECK (a.p.queueUiNoteOn (60, 80), "a second note-on on the held key is queued");
        std::this_thread::sleep_for (std::chrono::milliseconds (UiNoteQueue::kStaleMilliseconds + 150));
        CHECK (a.p.queueUiNoteOff (60) && b.p.queueUiNoteOff (60), "the keyboard releases its key");
        const auto x = renderProcessor (a.p, samples (1.5), 512, {});
        const auto y = renderProcessor (b.p, samples (1.5), 512, {});
        CHECK (a0.same (b0) && x.same (y) && a.p.getTelemetry().strikeCount.load() == 1,
               "a stale second note-on on a sounding UI key does not keep it from being released (max diff %.3g, %u strikes)",
               x.maxDiff (y), a.p.getTelemetry().strikeCount.load());
    }

    // A writer thread against the audio thread: every accepted note is played, every key released, no allocation.
    {
        Host h;
        std::atomic<bool> stop { false };
        long allocs = 0;
        bool finite = true;
        std::thread audio ([&]
        {
            juce::AudioBuffer<float> blk (2, 64);
            juce::MidiBuffer none;
            AllocationScope scope;
            while (! stop.load())
            {
                blk.clear();
                h.p.processBlock (blk, none);
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < 64; ++i)
                        finite = finite && std::isfinite (blk.getSample (c, i));
            }
            allocs = scope.count();
        });
        std::mt19937 rng (99u);
        int accepted = 0, acceptedFirst = 0;
        // Until every accepted note-on has been played (strikeCount is published at each block's end), or 10 s.
        auto waitUntilPlayed = [&h, &accepted]
        {
            const auto end = juce::Time::getMillisecondCounter() + 10000u;
            while ((int) h.p.getTelemetry().strikeCount.load() < accepted && juce::Time::getMillisecondCounter() < end)
                std::this_thread::sleep_for (std::chrono::milliseconds (1));
        };
        for (int i = 0; i < 3000; ++i)
        {
            if (i == 1500)
            {
                acceptedFirst = accepted;
                waitUntilPlayed();
            }
            const int key = 21 + (int) (rng() % 88u);
            accepted += h.p.queueUiNoteOn (key, 1 + (int) (rng() % 127u)) ? 1 : 0;
            if (rng() % 4u == 0)
                std::this_thread::yield();
            if (i >= 1500 && i % 10 == 0)  // the first half is a burst that fills the queue; the second is paced
                std::this_thread::sleep_for (std::chrono::milliseconds (1));
            h.p.queueUiNoteOff (key);
        }
        waitUntilPlayed(); // the audio thread reads the rest
        stop = true;
        audio.join();
        bool anyHeld = false;
        for (int k = 0; k < 128; ++k)
            anyHeld = anyHeld || h.p.isUiKeyDown (k);
        CHECK (allocs == 0, "writer thread against the audio thread: %ld allocations on the audio thread", allocs);
        CHECK (finite, "writer thread against the audio thread: finite output");
        CHECK ((int) h.p.getTelemetry().strikeCount.load() == accepted, "every accepted UI note-on was played (%u of %d)",
               h.p.getTelemetry().strikeCount.load(), accepted);
        CHECK (! anyHeld, "no UI key is left held");
        int idleAt = -1;
        for (int s = 1; s <= 40 && idleAt < 0; ++s)
        {
            renderProcessor (h.p, samples (1.0), 512, {});
            if (h.p.getTelemetry().activeVoices.load() == 0)
                idleAt = s;
        }
        CHECK (idleAt > 0, "no stuck note after 3000 UI note pairs from another thread (idle at %d s)", idleAt);
        std::printf ("  writer thread: %d of 3000 UI note-ons accepted and played (%d of the 1500 in a burst, %d of the 1500 paced),"
                     " 0 held after, %ld allocations, idle at %d s\n", accepted, acceptedFirst, accepted - acceptedFirst, allocs, idleAt);
    }

    // The editor: its native functions queue the notes, and its destructor releases the keys it holds.
    {
        Host h;
        double heldDb = 0.0;
        {
            auto editor = makeEditor (h.p);
            CHECK (editor != nullptr, "the editor was created");
            if (editor != nullptr)
            {
                CHECK (editor->getWidth() == 1120 && editor->getHeight() == 740, "the editor opens at 1120 x 740 (%d x %d)",
                       editor->getWidth(), editor->getHeight());
                editor->uiNoteOn (60, 100);
                editor->uiNoteOn (64, 80);
                editor->uiNoteOn (200, 500); // clamped to 127 and 127
                editor->uiNoteOff (64);
                editor->uiNoteOff (65);      // never pressed: nothing to release
                CHECK (h.p.isUiKeyDown (60) && ! h.p.isUiKeyDown (64) && h.p.isUiKeyDown (127) && ! h.p.isUiKeyDown (65),
                       "the UI's notes reach the processor");
                const auto played = renderProcessor (h.p, samples (0.3), 512, {});
                heldDb = played.levelDb (kFs, 0.1, 0.3);
                CHECK (heldDb > -60.0, "the UI's notes sound (%.1f dB)", heldDb);
            }
            // Destroyed here with C4 and the clamped top key still held.
        }
        CHECK (! h.p.isUiKeyDown (60) && ! h.p.isUiKeyDown (127), "the editor's destructor released the keys it held");
        const auto afterwards = renderProcessor (h.p, samples (3.0), 512, {});
        CHECK (afterwards.levelDb (kFs, 2.7, 3.0) < heldDb - 20.0, "the released keys are damped (%.1f dB)", afterwards.levelDb (kFs, 2.7, 3.0));
    }
}

//==============================================================================
// Automation smoothness (H2 item 4)
//==============================================================================

/** H1's context 0: a held Piano I chord with the pedal down (the weather at its defaults). */
std::vector<Event> heldChord()
{
    std::vector<Event> ev { { 960, cc (1, 64, 127) } };
    int i = 0;
    for (int key : { 36, 48, 55, 60, 64, 67, 76 })
        ev.push_back ({ 2400 + 37 * i++, on (1, key, 96) });
    return ev;
}

/** A processor with the weather at its defaults and `id` at `value` (Storm Follow at its default 0.5, unless `id` is
    storm_follow), prepared for blocks of `block`. With `activity` >= 0 it is the weather-alone reference beside the chord:
    no note plays there, so it is given the chord's storm instead: Storm Follow 0, and the wind speed and rain rate it
    has (the jumped value's, whichever parameter is jumped) passed through the engine's own law at the follow the
    scenario has and that activity. */
std::unique_ptr<Proc> preparedWith (const char* id, float value, int block, float activity = -1.0f)
{
    auto p = std::make_unique<Proc>();
    setParam (*p, id, value);
    if (activity >= 0.0f)
    {
        const float follow = getPlain (*p, "storm_follow");
        setParam (*p, "wind_speed", petrichor::atmos::stormFollowWind (getPlain (*p, "wind_speed"), follow, activity));
        setParam (*p, "rain_rate", petrichor::atmos::stormFollowRain (getPlain (*p, "rain_rate"), follow, activity));
        setParam (*p, "storm_follow", 0.0f);
    }
    p->setPlayConfigDetails (0, 2, kFs, block);
    p->prepareToPlay (kFs, block);
    return p;
}

/** The playing activity A of heldChord() at `seconds`: open-loop (note-ons alone), read from an engine that plays the
    chord's notes. */
float chordActivityAt (double seconds)
{
    petrichor::PetrichorEngine e;
    e.setParams (petrichor::EngineParams{});
    e.prepare (kFs, 512);
    std::vector<float> l (512), r (512);
    size_t pos = 0;
    auto advance = [&] (size_t to)
    {
        while (pos < to)
        {
            const size_t n = std::min<size_t> (512, to - pos);
            e.process (l.data(), r.data(), (int) n);
            pos += n;
        }
    };
    advance (960);
    e.setSustainPedal (true);
    int i = 0;
    for (int key : { 36, 48, 55, 60, 64, 67, 76 })
    {
        advance ((size_t) (2400 + 37 * i++));
        e.noteOn (key, 96);
    }
    advance ((size_t) std::llround (seconds * kFs));
    return e.getPlayingActivity();
}

/** A host's loop on two threads: an audio thread renders `total` samples in blocks of `block` after a first block of
    `firstBlock` (the events at their samples) while this thread, the message thread, pumps its messages and sets `id`
    to `to` with setValueNotifyingHost (the attachments' and the hosts' path).
    - Synchronous: the audio thread, having finished the block that ends at 1.0 s, waits for its next callback until
      the call is made, as a host's audio thread sits between callbacks: the jump lands at 1.0 s, H1's jump time, in
      every run.
    - Free-running: the call is made once 0.97 s are rendered, racing the audio thread (nearly always inside a
      processBlock); the audio thread waits for it only from 1.25 s on, so that it lands before then. */
struct ThreadedAutomation
{
    Output out;
    int changedStart = -1;      // the first sample of the first block after which the value read had changed
    int nextStart = -1;         // ... and of the block after it
    bool changedBefore = false; // the value had already changed before that block began (that block took it)
    long audioAllocations = 0;
};

ThreadedAutomation automateOnThreads (Proc& p, const char* id, float to, int total, int block, int firstBlock,
                                      const std::vector<Event>& events, bool synchronous)
{
    ThreadedAutomation r;
    r.out.l.assign ((size_t) total, 0.0f);
    r.out.r.assign ((size_t) total, 0.0f);
    auto* raw = p.apvts.getRawParameterValue (id);
    const float initial = raw->load();
    auto changed = [raw, initial] { return ! juce::exactlyEqual (raw->load(), initial); };
    std::atomic<int> rendered { 0 };
    std::atomic<bool> called { false };
    const int callAfter = samples (synchronous ? 1.0 : 0.97), holdFrom = synchronous ? callAfter : samples (1.25);

    std::thread audio ([&]
    {
        // The host's own memory, wrapped per block as hosts do (AudioBuffer::setSize would reallocate when a block
        // grows back to the constructed size: its channel list is rounded differently there).
        std::vector<float> left ((size_t) block), right ((size_t) block);
        float* const channels[2] = { left.data(), right.data() };
        juce::MidiBuffer midi;
        midi.ensureSize (4096);
        size_t next = 0;
        AllocationScope scope;
        for (int start = 0, n = 0; start < total; start += n)
        {
            n = std::min (start == 0 ? firstBlock : block, total - start);
            if (r.changedStart >= 0 && r.nextStart < 0)
                r.nextStart = start;
            midi.clear();
            for (; next < events.size() && events[next].sample < start + n; ++next)
                midi.addEvent (events[next].message, events[next].sample - start);
            juce::AudioBuffer<float> buffer (channels, 2, n); // refers to the memory: no allocation
            buffer.clear();
            const bool before = changed();
            p.processBlock (buffer, midi);
            if (r.changedStart < 0 && changed())
            {
                r.changedStart = start;
                r.changedBefore = before;
            }
            std::copy (buffer.getReadPointer (0), buffer.getReadPointer (0) + n, r.out.l.begin() + start);
            std::copy (buffer.getReadPointer (1), buffer.getReadPointer (1) + n, r.out.r.begin() + start);
            rendered.store (start + n);
            if (start + n >= callAfter && r.changedStart < 0)
            {
                std::this_thread::yield();                     // leave the message thread room near the jump
                while (start + n >= holdFrom && ! called.load()) // and wait for it (synchronous: at once)
                    std::this_thread::sleep_for (std::chrono::microseconds (100));
            }
        }
        r.audioAllocations = scope.count();
    });

    while (rendered.load() < callAfter)
        pump (1);
    auto* parameter = p.apvts.getParameter (id);
    parameter->setValueNotifyingHost (parameter->convertTo0to1 (to));
    called = true;
    while (rendered.load() < total)
        pump (1);
    audio.join();
    return r;
}

void runHostAutomation()
{
    // The host's blocks: a first block of 1.0 s mod `block` samples (none at 32; 2944 at 4096), then whole blocks, so
    // that a block boundary falls at 1.0 s, H1's jump time, for both sizes; 1.512 s in all (whole blocks for both).
    constexpr int jumpAt = 48000, total = 72576;
    auto firstBlockOf = [] (int block) { return jumpAt % block == 0 ? block : jumpAt % block; };
    constexpr size_t frame = 48, spread = 8, frames = 102; // 1 ms frames; +-8 ms envelope; [jump - 2 ms, jump + 100 ms]
    // The weather's own level beside the chord, as H1 measures it: the weather-alone renders' largest frame and step
    // over 0.66 s around the jump, from 0.5 s before it to 0.16 s after (H1: [0.5 s, 1.16 s) with the jump at 1.0 s).
    // The span keeps H1's length: the rain's rare large drops make the largest step of a longer span larger, and the
    // criterion and its negative control less sensitive.
    const size_t weatherBefore = (size_t) samples (0.5), weatherAfter = (size_t) samples (0.16);
    const auto chord = heldChord();
    const float chordActivity = chordActivityAt ((double) jumpAt / kFs);
    std::printf ("  chord activity A at the jump (1.0 s): %.3f; the weather-alone reference gets the same storm\n", (double) chordActivity);
    int cases = 0, clicks = 0, syncMismatch = 0, raceUnmatched = 0, insideBlock = 0;
    int splicesReal = 0, splicesCaught = 0, splicesFlagged = 0;
    long audioAllocations = 0;
    double worstFrame = -400.0, worstStep = 0.0, raceEarliest = 1.0e9, raceLatest = 0.0;
    std::string worstFrameCase, worstStepCase;

    for (const auto& spec : all())
    {
        for (int block : { 32, 4096 })
        {
            const float values[2] = { spec.min, spec.max };
            const int firstBlock = firstBlockOf (block);
            Output constant[2], weatherAlone[2];
            for (int v = 0; v < 2; ++v)
            {
                constant[v] = renderProcessor (*preparedWith (spec.id, values[v], block), total, block, chord, nullptr, firstBlock);
                weatherAlone[v] = renderProcessor (*preparedWith (spec.id, values[v], block, chordActivity), total, block, {}, nullptr, firstBlock);
            }
            // The offline render with the jump at the start of the block that starts at sample `at`.
            auto offlineJump = [&] (int from, int to, int at)
            {
                auto q = preparedWith (spec.id, values[from], block);
                Proc& qp = *q;
                return renderProcessor (qp, total, block, chord, [&] (int start)
                {
                    if (start == at)
                        setParam (qp, spec.id, values[to]);
                }, firstBlock);
            };
            for (int dir = 0; dir < 2; ++dir)
            {
                const int from = dir, to = 1 - dir;
                const std::string name = std::string (spec.id) + " b" + std::to_string (block) + (dir == 0 ? " min->max" : " max->min");
                ++cases;

                // 1. Synchronous: the jump at 1.0 s, judged by H1's criterion.
                const size_t j = (size_t) jumpAt;
                {
                    auto p = preparedWith (spec.id, values[from], block);
                    const auto run = automateOnThreads (*p, spec.id, values[to], total, block, firstBlock, chord, true);
                    audioAllocations += run.audioAllocations;
                    const bool atBoundary = run.changedStart == jumpAt && run.changedBefore;
                    const bool same = atBoundary && offlineJump (from, to, jumpAt).same (run.out);
                    syncMismatch += same ? 0 : 1;
                    CHECK (same, "%s, synchronous: the block at %d takes the value (taken by the block at %d%s) and the render equals"
                           " the offline one", name.c_str(), jumpAt, run.changedStart, run.changedBefore ? "" : ", during it");
                    if (! same)
                        continue;
                    const size_t w0 = j - 2 * frame;
                    double weatherFrame[2] = {}, weatherStep[2] = {};
                    for (int v = 0; v < 2; ++v)
                        for (int ch = 0; ch < 2; ++ch)
                        {
                            const auto& x = ch == 0 ? weatherAlone[v].l : weatherAlone[v].r;
                            const size_t s0 = j - weatherBefore, s1 = j + weatherAfter;
                            const auto fx = clickmetric::clickFrames (x, kFs, s0, (s1 - s0) / frame);
                            weatherFrame[ch] = std::max (weatherFrame[ch], *std::max_element (fx.begin(), fx.end()));
                            weatherStep[ch] = std::max (weatherStep[ch], clickmetric::maxStep (x, s0, s1));
                        }

                    // H1's criterion, both channels, against the constant renders A (old value) and B (new value).
                    clickmetric::ClickResult res;
                    char detail[256] = "";
                    for (int ch = 0; ch < 2; ++ch)
                    {
                        clickmetric::ClickResult cr;
                        clickmetric::judgeClicks (ch == 0 ? run.out.l : run.out.r, ch == 0 ? constant[from].l : constant[from].r,
                                                  ch == 0 ? constant[to].l : constant[to].r, kFs, w0, frames, spread,
                                                  weatherFrame[ch], weatherStep[ch], cr);
                        if (! cr.enforced && res.enforced)
                            std::snprintf (detail, sizeof detail, "ch %d %s", ch, cr.detail);
                        res.enforced = res.enforced && cr.enforced;
                        res.frameMargin = std::max (res.frameMargin, cr.frameMargin);
                        res.stepRatio = std::max (res.stepRatio, cr.stepRatio);
                    }
                    if (res.frameMargin > worstFrame) { worstFrame = res.frameMargin; worstFrameCase = name; }
                    if (res.stepRatio > worstStep)    { worstStep = res.stepRatio; worstStepCase = name; }
                    clicks += res.enforced ? 0 : 1;
                    CHECK (res.enforced, "%s (jump at %.3f s): %s", name.c_str(), (double) j / kFs, detail);

                    // The negative control: the hard splice A | B at the jump must be flagged where it is a real step.
                    clickmetric::SpliceResult sr;
                    for (int ch = 0; ch < 2; ++ch)
                        clickmetric::judgeSplice (ch == 0 ? constant[from].l : constant[from].r, ch == 0 ? constant[to].l : constant[to].r,
                                                  j, (size_t) total, kFs, w0, frames, spread, weatherFrame[ch], weatherStep[ch], sr);
                    splicesReal += sr.real ? 1 : 0;
                    splicesCaught += (sr.real && sr.flagged) ? 1 : 0;
                    splicesFlagged += sr.flagged ? 1 : 0;
                    CHECK (! sr.real || sr.flagged, "negative control: the hard splice of %s (step %.1f x local) must be flagged",
                           name.c_str(), sr.ratio);
                }

                // 2. Free-running: the call races processBlock. The render must equal, bit for bit, the offline render
                // with the jump at the start of the block that took the new value (the next block if the call fell
                // inside one): the value is read once per block, whole, at its start.
                {
                    auto p = preparedWith (spec.id, values[from], block);
                    const auto run = automateOnThreads (*p, spec.id, values[to], total, block, firstBlock, chord, false);
                    audioAllocations += run.audioAllocations;
                    std::vector<int> candidates;
                    if (run.changedStart >= 0)
                    {
                        candidates.push_back (run.changedStart);
                        if (! run.changedBefore && run.nextStart >= 0)
                            candidates.push_back (run.nextStart);
                    }
                    int took = -1;
                    for (int at : candidates)
                        if (offlineJump (from, to, at).same (run.out))
                        {
                            took = at;
                            break;
                        }
                    raceUnmatched += took >= 0 ? 0 : 1;
                    insideBlock += run.changedBefore ? 0 : 1;
                    if (took >= 0)
                    {
                        raceEarliest = std::min (raceEarliest, took / kFs);
                        raceLatest = std::max (raceLatest, took / kFs);
                    }
                    CHECK (took >= 0, "%s, free-running: the render equals the offline render with the jump at the block at %d%s",
                           name.c_str(), run.changedStart, run.changedBefore ? "" : " or the next");
                }
            }
        }
    }
    std::printf ("  host loop, synchronous (the call between the blocks that meet at 1.000 s; block 4096 after a first block of"
                 " 2944): %d jumps,"
                 " %d click, %d not at the expected block or not equal to the offline render\n", cases, clicks, syncMismatch);
    std::printf ("  worst frame %+.1f dB against its line (%s), worst step %.2f of its line (%s)\n", worstFrame, worstFrameCase.c_str(),
                 worstStep, worstStepCase.c_str());
    std::printf ("  negative control (hard splices A | B at the jump): %d real (step > %.0f x local), %d of them flagged; %d of %d flagged in all\n",
                 splicesReal, clickmetric::kRealStep, splicesCaught, splicesFlagged, cases);
    std::printf ("  host loop, free-running (the call races processBlock): %d jumps, %d called inside a block, %d not equal to the"
                 " offline render with the jump at the block that took it; jumps at %.3f to %.3f s\n", cases, insideBlock, raceUnmatched,
                 raceEarliest, raceLatest);
    std::printf ("  allocations on the audio thread over all %d runs: %ld\n", 2 * cases, audioAllocations);
    CHECK (splicesReal > 0 && splicesCaught == splicesReal, "every real splice must be flagged (%d of %d)", splicesCaught, splicesReal);
    CHECK (audioAllocations == 0, "no allocation on the audio thread while the message thread automates (%ld)", audioAllocations);
}

/** What a host sees of the parameters: gesture begin ('b') and end ('e') and value changes ('v'), by index. */
struct HostListener final : juce::AudioProcessorListener
{
    void audioProcessorParameterChanged (juce::AudioProcessor*, int index, float) override          { add ('v', index); }
    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override              {}
    void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int index) override     { add ('b', index); }
    void audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int index) override       { add ('e', index); }

    void add (char what, int index)
    {
        const juce::ScopedLock sl (lock);
        log.push_back ({ what, index });
    }
    /** The sequence for one parameter, e.g. "bvve". */
    std::string of (int index) const
    {
        const juce::ScopedLock sl (lock);
        std::string s;
        for (const auto& e : log)
            if (e.second == index)
                s += e.first;
        return s;
    }
    void clear()
    {
        const juce::ScopedLock sl (lock);
        log.clear();
    }

    juce::CriticalSection lock;
    std::vector<std::pair<char, int>> log;
};

/** "b", one or more "v", "e", repeated `gestures` times. */
bool isGestures (const std::string& s, int gestures)
{
    size_t i = 0;
    for (int g = 0; g < gestures; ++g)
    {
        if (i >= s.size() || s[i++] != 'b')
            return false;
        const size_t firstValue = i;
        while (i < s.size() && s[i] == 'v')
            ++i;
        if (i == firstValue || i >= s.size() || s[i++] != 'e')
            return false;
    }
    return i == s.size();
}

void runRelayAutomation()
{
    Host h (true);
    HostListener host;
    h.p.addListener (&host);

    // An audio thread runs throughout, as in a host.
    std::atomic<bool> stop { false };
    long allocs = 0;
    bool finite = true;
    std::thread audio ([&]
    {
        juce::AudioBuffer<float> blk (2, 512);
        juce::MidiBuffer none;
        AllocationScope scope;
        while (! stop.load())
        {
            blk.clear();
            h.p.processBlock (blk, none);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < 512; ++i)
                    finite = finite && std::isfinite (blk.getSample (c, i));
            std::this_thread::sleep_for (std::chrono::milliseconds (5));
        }
        allocs = scope.count();
    });

    {
        auto editor = makeEditor (h.p);
        CHECK (editor != nullptr, "the editor was created");
        if (editor != nullptr)
        {
            EditorWindow window (*editor);
            auto* web = findWebView (*editor);
            const auto t0 = juce::Time::getMillisecondCounter();
            const bool ready = web != nullptr && waitForPage (*web, 60000);
            CHECK (ready, "the editor's page loaded with the JUCE backend under Xvfb");
            std::printf ("  relays: page %s after %.1f s\n", ready ? "ready" : "NOT ready", (juce::Time::getMillisecondCounter() - t0) / 1000.0);
            if (ready)
            {
                // UI -> plug-in: the slider events of frontend/src/juce.js, emitted in the page.
                int followed = 0, gestured = 0;
                for (const auto& s : all())
                {
                    auto* parameter = h.p.apvts.getParameter (s.id);
                    const int index = parameter->getParameterIndex();
                    const float tolerance = 1.0e-4f * (s.max - s.min);
                    const float mid = s.min + 0.25f * (s.max - s.min);
                    auto gesture = [&] (std::initializer_list<float> values)
                    {
                        juce::String js = "(function(){const b=window.__JUCE__.backend,id='__juce__slider" + juce::String (s.id) + "';"
                                          "b.emitEvent(id,{eventType:'sliderDragStarted'});";
                        for (float v : values)
                            js << "b.emitEvent(id,{eventType:'valueChanged',value:" << juce::String (v, 6) << "});";
                        js << "b.emitEvent(id,{eventType:'sliderDragEnded'});return 'sent';})()";
                        return evaluate (*web, js, 5000);
                    };
                    host.clear();
                    const auto sent1 = gesture ({ mid, s.max });
                    waitUntil ([&] { return host.of (index).find ('e') != std::string::npos; }, 5000);
                    const float afterFirst = getPlain (h.p, s.id);
                    const auto sent2 = gesture ({ s.defaultValue });
                    waitUntil ([&] { const auto q = host.of (index); return std::count (q.begin(), q.end(), 'e') >= 2; }, 5000);
                    const float afterSecond = getPlain (h.p, s.id);
                    const auto sequence = host.of (index);
                    const bool follows = sent1 == "sent" && sent2 == "sent" && std::abs (afterFirst - s.max) <= tolerance
                                         && std::abs (afterSecond - s.defaultValue) <= tolerance;
                    const bool gestures = isGestures (sequence, 2);
                    followed += follows ? 1 : 0;
                    gestured += gestures ? 1 : 0;
                    CHECK (follows, "%s follows its relay: %.5f after the drag to max %.5f, %.5f after the drag to default %.5f (%s, %s)", s.id,
                           afterFirst, s.max, afterSecond, s.defaultValue, sent1.toRawUTF8(), sent2.toRawUTF8());
                    CHECK (gestures, "%s: the host sees begin, value changes, end, twice (\"%s\")", s.id, sequence.c_str());
                }
                std::printf ("  relays, UI -> plug-in: %d of %zu parameters follow their sliders; %d show begin / change / end twice to the host\n",
                             followed, all().size(), gestured);

                // Plug-in -> UI: a host-side change arrives in the page as the relay's valueChanged.
                juce::String install = "(function(){window.__petrichorSeen={};const ids=[";
                for (const auto& s : all())
                    install << "'" << s.id << "',";
                install << "];for(const id of ids)window.__JUCE__.backend.addEventListener('__juce__slider'+id,function(e){"
                           "if(e&&e.eventType==='valueChanged')window.__petrichorSeen[id]=e.value;});return 'ok';})()";
                CHECK (evaluate (*web, install, 5000) == "ok", "listeners installed in the page");
                int arrived = 0;
                for (const auto& s : all())
                {
                    setParam (h.p, s.id, s.min + 0.6f * (s.max - s.min));
                    const float expected = getPlain (h.p, s.id);
                    const float tolerance = 1.0e-4f * (s.max - s.min);
                    juce::String seen;
                    const bool ok = waitUntil ([&]
                    {
                        seen = evaluate (*web, "String(window.__petrichorSeen['" + juce::String (s.id) + "'])", 2000);
                        return seen.containsOnly ("0123456789.-+eE") && seen.isNotEmpty()
                               && std::abs (seen.getFloatValue() - expected) <= tolerance;
                    }, 5000);
                    arrived += ok ? 1 : 0;
                    CHECK (ok, "%s: the host's change (%.5f) reaches the page (\"%s\")", s.id, expected, seen.toRawUTF8());
                }
                std::printf ("  relays, plug-in -> UI: %d of %zu host-side changes arrive in the page as valueChanged\n", arrived, all().size());
            }
        }
    }
    stop = true;
    audio.join();
    h.p.removeListener (&host);
    CHECK (finite, "the audio thread's output stayed finite while the UI automated");
    CHECK (allocs == 0, "no allocation on the audio thread while the UI automated (%ld)", allocs);
}

void runAutomation()
{
    std::printf ("Automation smoothness\n");
    runAllocationSelfCheck ("automation");
    runHostAutomation();
    runRelayAutomation();
}

//==============================================================================
// Editor lifecycle (H2 item 5)
//==============================================================================

/** The resident set of this process (kB), from /proc/self/status. */
long residentKb()
{
    std::ifstream f ("/proc/self/status");
    std::string line;
    while (std::getline (f, line))
        if (line.rfind ("VmRSS:", 0) == 0)
            return std::atol (line.c_str() + 6);
    return -1;
}

/** Live processes started by this run (their environment carries this run's PETRICHOR_TEST_TAG, which they keep when
    reparented) whose command line contains `what`. Linux only. */
std::vector<int> processesOfThisRun (const std::string& what)
{
    std::vector<int> found;
   #if JUCE_LINUX
    const char* tag = std::getenv ("PETRICHOR_TEST_TAG");
    if (tag == nullptr)
        return found;
    const std::string needle = std::string ("PETRICHOR_TEST_TAG=") + tag;
    for (const auto& dir : juce::File ("/proc").findChildFiles (juce::File::findDirectories, false))
    {
        const auto name = dir.getFileName();
        if (! name.containsOnly ("0123456789") || name.getIntValue() == (int) getpid())
            continue;
        std::ifstream envFile ((dir.getFullPathName() + "/environ").toStdString(), std::ios::binary);
        const std::string env ((std::istreambuf_iterator<char> (envFile)), std::istreambuf_iterator<char>());
        bool tagged = false;
        for (size_t at = 0; at < env.size();)
        {
            const size_t endOfEntry = env.find ('\0', at);
            const auto entry = env.substr (at, endOfEntry == std::string::npos ? std::string::npos : endOfEntry - at);
            tagged = tagged || entry == needle;
            if (endOfEntry == std::string::npos)
                break;
            at = endOfEntry + 1;
        }
        if (! tagged)
            continue;
        std::ifstream cmdFile ((dir.getFullPathName() + "/cmdline").toStdString(), std::ios::binary);
        std::string cmd ((std::istreambuf_iterator<char> (cmdFile)), std::istreambuf_iterator<char>());
        std::replace (cmd.begin(), cmd.end(), '\0', ' ');
        if (cmd.find (what) != std::string::npos)
            found.push_back (name.getIntValue());
    }
   #else
    juce::ignoreUnused (what);
   #endif
    return found;
}

void runLifecycle()
{
    std::printf ("Editor lifecycle\n");
    constexpr int cycles = 20;
    struct Size { int w, h, expectedW, expectedH; };
    const Size sizes[] = { { 1120, 740, 1120, 740 }, { 900, 600, 900, 600 }, { 2000, 1400, 2000, 1400 },
                           { 800, 500, 900, 600 }, { 2100, 1500, 2000, 1400 } };
    Proc p; // one processor for all cycles, as a host keeps the plug-in while its window opens and closes
    p.setPlayConfigDetails (0, 2, kFs, 512);
    p.prepareToPlay (kFs, 512);
    std::vector<long> rss;
    int loaded = 0, sizedOk = 0, helpersSeen = 0, helpersLeft = 0, released = 0;
    bool constrainerOk = true;
    for (int cycle = 1; cycle <= cycles; ++cycle)
    {
        bool pageReady = false;
        int webProcesses = 0;
        std::string sizeReport;
        {
            auto editor = makeEditor (p);
            if (editor == nullptr)
            {
                CHECK (false, "cycle %d: the editor was created", cycle);
                break;
            }
            if (auto* c = editor->getConstrainer())
                constrainerOk = constrainerOk && c->getMinimumWidth() == 900 && c->getMinimumHeight() == 600
                                && c->getMaximumWidth() == 2000 && c->getMaximumHeight() == 1400;
            else
                constrainerOk = false;
            // JUCE opens the X display here, in the editor, after its WebKit helper has started GTK (as in a host,
            // where the plug-in's JUCE is its own). On a bare Xvfb (no window manager) the test must not open it
            // first: JUCE would then look up the _NET_WM atoms before any client created them, and write a window
            // property with atom 0 later (BadAtom; JUCE 8.0.9 XWindowSystem::removeWindowDecorations).
            auto window = std::make_unique<EditorWindow> (*editor);
            if (cycle == 1)
                if (const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
                    std::printf ("  display %d x %d\n", display->totalArea.getWidth(), display->totalArea.getHeight());
            auto* web = findWebView (*editor);
            pageReady = web != nullptr && waitForPage (*web, 60000);
            loaded += pageReady ? 1 : 0;
            webProcesses = (int) processesOfThisRun ("WebKitWebProcess").size();
            helpersSeen += webProcesses > 0 ? 1 : 0;
            for (const auto& s : sizes)
            {
                // A host's resize request goes through the editor's constrainer (AudioProcessorEditor::setBoundsConstrained).
                editor->setBoundsConstrained ({ editor->getX(), editor->getY(), s.w, s.h });
                pump (1000);
                const bool ok = editor->getWidth() == s.expectedW && editor->getHeight() == s.expectedH && web != nullptr
                                && web->getBounds() == editor->getLocalBounds()
                                && window->getContentComponent() == editor.get();
                sizedOk += ok ? 1 : 0;
                sizeReport += (sizeReport.empty() ? "" : ", ") + std::to_string (s.w) + "x" + std::to_string (s.h) + "->"
                            + std::to_string (editor->getWidth()) + "x" + std::to_string (editor->getHeight()) + (ok ? "" : " (!)");
            }
            window.reset(); // a host closes its window, then deletes the editor (editorBeingDeleted first)
            editor.reset();
            released += p.getActiveEditor() == nullptr ? 1 : 0;
        }
        // The editor's helper and WebKit's processes exit (JUCE waits for its helper; WebKit's follow it).
        int left = 0;
        for (int i = 0; i < 100; ++i)
        {
            left = (int) (processesOfThisRun ("WebKit").size() + processesOfThisRun ("--juce-gtkwebkitfork-child").size());
            if (left == 0)
                break;
            pump (100);
        }
        helpersLeft += left;
        rss.push_back (residentKb());
        std::printf ("  cycle %2d: page %s, %d WebKitWebProcess while open, %d helper processes left after closing, RSS %.1f MB; %s\n",
                     cycle, pageReady ? "ready" : "NOT ready", webProcesses, left, (double) rss.back() / 1024.0, sizeReport.c_str());
    }
    const double growthMb = rss.size() >= 20 ? (double) (rss[19] - rss[1]) / 1024.0 : 1.0e9;
    std::printf ("  RSS after cycle 2: %.1f MB, after cycle 20: %.1f MB, growth over 18 cycles %.1f MB\n",
                 rss.size() >= 2 ? (double) rss[1] / 1024.0 : 0.0, rss.size() >= 20 ? (double) rss[19] / 1024.0 : 0.0, growthMb);
    CHECK ((int) rss.size() == cycles, "all %d cycles ran (%zu)", cycles, rss.size());
    CHECK (constrainerOk, "the editor's constrainer limits are 900 x 600 to 2000 x 1400");
    CHECK (loaded == cycles, "the page loaded in every cycle (%d of %d)", loaded, cycles);
    CHECK (sizedOk == cycles * 5, "every size is exact or clamped to the limits (%d of %d)", sizedOk, cycles * 5);
    CHECK (helpersSeen == cycles, "WebKitWebProcess was found while the editor was open, every cycle (%d of %d): the leftover check can see it",
           helpersSeen, cycles);
    CHECK (released == cycles, "the processor holds no editor after each close (%d of %d)", released, cycles);
    CHECK (helpersLeft == 0, "no helper or WebKit process is left after closing (%d in all)", helpersLeft);
    CHECK (growthMb <= 30.0, "RSS growth after cycle 2 over 18 cycles: %.1f MB (<= 30)", growthMb);
}

} // namespace

//==============================================================================
#if JUCE_LINUX
extern "C" int juce_gtkWebkitMain (int argc, const char* const* argv); // JUCE's WebKit helper (juce_gui_extra)
#endif

int main (int argc, char** argv)
{
   #if JUCE_LINUX
    // The editor's WebKit helper: makeEditor has JUCE fork and exec this binary with this flag, as the Standalone does.
    if (argc >= 2 && std::strcmp (argv[1], "--juce-gtkwebkitfork-child") == 0)
        return juce_gtkWebkitMain (argc, argv);
    // Processes started by this run carry this tag in their environment (the lifecycle's leftover check).
    setenv ("PETRICHOR_TEST_TAG", std::to_string ((long) getpid()).c_str(), 1);
   #endif
    std::setvbuf (stdout, nullptr, _IOLBF, 0); // the editor's web helper forks: no unflushed text to duplicate
    juce::ScopedJuceInitialiser_GUI juceInit;
    const juce::String filter = argc > 1 ? juce::String (argv[1]).toLowerCase() : juce::String();
    auto wanted = [&] (const char* name) { return filter.isEmpty() || juce::String (name).contains (filter); };

    // The positive control of the lifecycle's leak check (check_h2.sh item 5): one processor leaked on purpose, which
    // a Debug build's leak detector must report ("Leaked objects") at exit. Only when asked for by its exact name.
    if (filter == "leakcontrol")
    {
        auto* leaked = new Proc();
        juce::ignoreUnused (leaked);
        std::printf ("leak control: one PetrichorAudioProcessor leaked on purpose\n");
        return 0;
    }

    if (wanted ("state"))      runState();
    if (wanted ("hygiene"))    runHygiene();
    if (wanted ("midi"))       runMidi();
    if (wanted ("automation")) runAutomation();
    if (wanted ("lifecycle"))  runLifecycle();

    std::printf ("%d checks, %d failures\n", nChecks, nFailures);
    return nFailures == 0 ? 0 : 1;
}
