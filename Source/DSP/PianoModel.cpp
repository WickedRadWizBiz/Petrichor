#include "PianoModel.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace petrichor
{

namespace data
{
    // Source/DSP/Data/piano_model.bin, embedded at build time by Tools/BinToCpp.
    extern const std::uint32_t pianoModelWords[];
    extern const std::size_t pianoModelBytes;
}

namespace
{
    constexpr double kPi = 3.14159265358979323846;
    constexpr std::int16_t kSilent = -32768;
    constexpr std::size_t kMaxModesPerAnchor = 4096;   // far above any real table; a bound against corrupt counts
    constexpr std::size_t kMaxAnchors = 128;

    /** Bounds-checked little-endian reader over a byte range. Reads past the end set `ok` false and return 0. */
    struct Reader
    {
        const std::uint8_t* p;
        std::size_t n, pos = 0;
        bool ok = true;

        bool need (std::size_t k) noexcept
        {
            if (pos > n || k > n - pos) { ok = false; return false; }
            return true;
        }
        std::uint32_t u32() noexcept
        {
            if (! need (4)) return 0;
            const std::uint32_t v = (std::uint32_t) p[pos] | ((std::uint32_t) p[pos + 1] << 8)
                                  | ((std::uint32_t) p[pos + 2] << 16) | ((std::uint32_t) p[pos + 3] << 24);
            pos += 4;
            return v;
        }
        std::uint32_t u16() noexcept
        {
            if (! need (2)) return 0;
            const std::uint32_t v = (std::uint32_t) p[pos] | ((std::uint32_t) p[pos + 1] << 8);
            pos += 2;
            return v;
        }
        std::uint32_t u8() noexcept { if (! need (1)) return 0; return p[pos++]; }
        float f32() noexcept
        {
            const std::uint32_t v = u32();
            float f;
            std::memcpy (&f, &v, sizeof f);
            return f;
        }
        void skip (std::size_t k) noexcept { if (need (k)) pos += k; }
    };

    struct Span { const std::uint8_t* p = nullptr; std::size_t n = 0; bool present = false; };
}

//==============================================================================
const PianoModel& PianoModel::instance()
{
    static const PianoModel model = []
    {
        PianoModel m;
        // The embedded words are little-endian packed bytes (Tools/BinToCpp.cpp): unpack with shifts.
        // Built once, before any audio runs; no exceptions (the web build compiles without them).
        std::vector<std::uint8_t> raw (data::pianoModelBytes);
        for (std::size_t i = 0; i < raw.size(); ++i)
            raw[i] = (std::uint8_t) ((data::pianoModelWords[i >> 2] >> (8u * (unsigned) (i & 3u))) & 0xFFu);
        m.load (raw.data(), raw.size());
        return m;
    }();
    return model;
}

void PianoModel::load (const std::uint8_t* src, std::size_t size)
{
    valid = false;
    anchors.clear();
    bytes.clear();
    creditText.clear();
    if (src == nullptr || size == 0)
        return;
    bytes.assign (src, src + size);
    valid = parse();
    if (! valid)
    {
        anchors.clear();
        bytes.clear();
        creditText.clear();
    }
}

bool PianoModel::parse() noexcept
{
    const std::uint8_t* d = bytes.data();
    const std::size_t size = bytes.size();
    if (size < 8 || std::memcmp (d, "PTM2", 4) != 0)
        return false;
    Reader top { d, size };
    top.skip (4);
    if ((std::size_t) top.u32() != size)
        return false;

    enum { HEAD, KEYS, STRG, META, kTags };
    static const char* const names[kTags] = { "HEAD", "KEYS", "STRG", "META" };
    Span spans[kTags];
    while (top.pos < size)
    {
        if (size - top.pos < 8)
            return false;
        const std::uint8_t* tag = d + top.pos;
        top.skip (4);
        const std::size_t len = top.u32();
        if (len > size - top.pos)
            return false;
        for (int t = 0; t < kTags; ++t)
            if (std::memcmp (tag, names[t], 4) == 0)
            {
                if (spans[t].present)
                    return false;                       // duplicate section
                spans[t] = { d + top.pos, len, true };
            }
        top.skip (len);                                  // unknown tags (GLOB, STRK, ...) are skipped
    }
    if (! (spans[HEAD].present && spans[KEYS].present && spans[STRG].present))
        return false;

    // HEAD
    Reader h { spans[HEAD].p, spans[HEAD].n };
    const std::uint32_t version = h.u32(), layers = h.u32(), nAnchors = h.u32();
    h.f32();                                             // global gain (1.0; reserved)
    const float step = h.f32();
    h.f32();                                             // silent floor
    for (int l = 0; l < kLayers; ++l)
        centres[l] = (int) h.u8();
    if (! h.ok || version != (std::uint32_t) kVersion || layers != (std::uint32_t) kLayers
        || nAnchors == 0 || nAnchors > kMaxAnchors || ! (step > 0.0f && step < 1.0f))
        return false;
    for (int l = 0; l < kLayers; ++l)
        if (centres[l] < 1 || centres[l] > 127 || (l > 0 && centres[l] <= centres[l - 1]))
            return false;
    magStepDb = step;

    // KEYS
    Reader k { spans[KEYS].p, spans[KEYS].n };
    if (k.u32() != nAnchors || spans[KEYS].n != 4 + (std::size_t) nAnchors * kKeyRecord)
        return false;
    std::size_t totalModes = 0;
    anchors.reserve (nAnchors);
    for (std::uint32_t i = 0; i < nAnchors; ++i)
    {
        Anchor a;
        a.key = (int) k.u8();
        k.u8();
        a.modes = (int) k.u16();
        a.strikeModes = (int) k.u16();
        k.u16();
        a.f1 = k.f32();
        a.levelDb = k.f32();
        for (int l = 0; l < kLayers; ++l)
            a.onset[l] = k.f32();
        if (! k.ok || a.key > 127 || (std::size_t) a.modes > kMaxModesPerAnchor || ! (a.f1 > 0.0f) || ! std::isfinite (a.f1)
            || ! std::isfinite (a.levelDb) || (! anchors.empty() && a.key <= anchors.back().key))
            return false;
        for (int l = 0; l < kLayers; ++l)
            if (! std::isfinite (a.onset[l]))
                return false;
        a.strgOffset = (std::size_t) (spans[STRG].p - d) + totalModes * kModeRecord;
        totalModes += (std::size_t) a.modes;
        anchors.push_back (a);
    }

    // STRG: exactly the records the KEYS counts account for, every frequency and decay finite and sane.
    if (spans[STRG].n != totalModes * kModeRecord)
        return false;
    for (const auto& a : anchors)
        for (int m = 0; m < a.modes; ++m)
        {
            const std::size_t at = a.strgOffset + (std::size_t) m * kModeRecord;
            const float r = readF32 (at + 2), s = readF32 (at + 6);
            if (! (std::isfinite (r) && r > 0.0f && r < 1000.0f && std::isfinite (s) && s >= 0.0f && s < 1.0e5f))
                return false;
        }

    // META: the credit string (optional content, but when present it must be inside the section)
    if (spans[META].present)
    {
        Reader m { spans[META].p, spans[META].n };
        const std::size_t n = m.u32();
        if (m.ok && n <= spans[META].n - 4)
        {
            const char* text = (const char*) spans[META].p + 4;
            creditText.assign (text, text + n);
            creditText.push_back ('\0');
        }
    }
    return true;
}

float PianoModel::readF32 (std::size_t at) const noexcept
{
    const std::uint32_t v = (std::uint32_t) bytes[at] | ((std::uint32_t) bytes[at + 1] << 8)
                          | ((std::uint32_t) bytes[at + 2] << 16) | ((std::uint32_t) bytes[at + 3] << 24);
    float f;
    std::memcpy (&f, &v, sizeof f);
    return f;
}

std::int16_t PianoModel::readI16 (std::size_t at) const noexcept
{
    return (std::int16_t) (std::uint16_t) ((std::uint32_t) bytes[at] | ((std::uint32_t) bytes[at + 1] << 8));
}

//==============================================================================
bool PianoModel::amplitudeDbPhase (int a, int m, int layer, int channel, double& db, double& phase) const noexcept
{
    db = -1000.0;
    phase = 0.0;
    if (! modeOk (a, m) || layer < 0 || layer >= kLayers || channel < 0 || channel >= kChannels)
        return false;
    const std::size_t at = modeBase (a, m) + 10 + (std::size_t) (layer * kChannels + channel) * 4;
    const std::int16_t q = readI16 (at);
    if (q == kSilent)
        return false;
    db = (double) q * (double) magStepDb;
    phase = (double) readI16 (at + 2) * kPi / 32768.0;
    return true;
}

std::complex<float> PianoModel::amplitude (int a, int m, int layer, int channel) const noexcept
{
    double db, ph;
    if (! amplitudeDbPhase (a, m, layer, channel, db, ph))
        return { 0.0f, 0.0f };
    const double mag = std::pow (10.0, db / 20.0);
    return { (float) (mag * std::cos (ph)), (float) (mag * std::sin (ph)) };
}

int PianoModel::nearestAnchor (int midiKey, int& semitones) const noexcept
{
    semitones = 0;
    if (! valid || anchors.empty())
        return -1;
    int best = 0, bestD = std::abs (midiKey - anchors[0].key);
    for (int i = 1; i < (int) anchors.size(); ++i)
    {
        const int dd = std::abs (midiKey - anchors[(size_t) i].key);
        if (dd < bestD) { bestD = dd; best = i; }       // strict: ties go to the lower anchor
    }
    semitones = midiKey - anchors[(size_t) best].key;
    return best;
}

float PianoModel::transposeRatio (int semitones) noexcept
{
    return (float) std::pow (2.0, (double) semitones / 12.0);
}

PianoModel::LayerBlend PianoModel::layerBlend (float velocity) const noexcept
{
    LayerBlend b;
    if (! valid)
        return b;
    const float v = std::isfinite (velocity) ? velocity : 0.0f;
    const float c0 = (float) centres[0], cN = (float) centres[kLayers - 1];
    if (v <= c0)
    {
        b.scale = std::max (v, 1.0e-3f) / c0;           // below layer 1: 20 log10 (v / v1)
        return b;
    }
    if (v >= cN)
    {
        b.layer[0] = kLayers - 1;
        return b;
    }
    int j = 0;                                           // centres[j] <= v < centres[j + 1]
    while (j + 2 < kLayers && (float) centres[j + 1] <= v)
        ++j;
    b.layer[0] = j;
    if (v == (float) centres[j])
        return b;
    const float a = (v - (float) centres[j]) / (float) (centres[j + 1] - centres[j]);
    b.count = 2;
    b.layer[1] = j + 1;
    b.weight[0] = 1.0f - a;
    b.weight[1] = a;
    return b;
}

std::complex<float> PianoModel::amplitudeAt (int a, int m, const LayerBlend& blend, int channel) const noexcept
{
    if (blend.count == 1)
        return amplitude (a, m, blend.layer[0], channel) * blend.scale;
    double db0, ph0, db1, ph1;
    const bool s0 = ! amplitudeDbPhase (a, m, blend.layer[0], channel, db0, ph0);
    const bool s1 = ! amplitudeDbPhase (a, m, blend.layer[1], channel, db1, ph1);
    if (s0 && s1)
        return { 0.0f, 0.0f };
    constexpr double kFloorDb = -6000.0;                 // a silent side counts as 1e-300 (log domain), as in model.py
    if (s0) db0 = kFloorDb;
    if (s1) db1 = kFloorDb;
    const double w1 = (double) blend.weight[1];
    const double db = (1.0 - w1) * db0 + w1 * db1;
    double dphi = ph1 - ph0;                             // shortest arc
    while (dphi > kPi) dphi -= 2.0 * kPi;
    while (dphi <= -kPi) dphi += 2.0 * kPi;
    const double ph = ph0 + w1 * dphi;
    const double mag = std::pow (10.0, db / 20.0);
    return { (float) (mag * std::cos (ph)), (float) (mag * std::sin (ph)) };
}

float PianoModel::onsetAt (int a, const LayerBlend& blend) const noexcept
{
    const float o0 = onset (a, blend.layer[0]);
    if (blend.count == 1)
        return o0;
    return blend.weight[0] * o0 + blend.weight[1] * onset (a, blend.layer[1]);
}

} // namespace petrichor
