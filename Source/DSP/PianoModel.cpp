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

    /** The Salamander SFZ's velocity gain (linear): 1 + t ((v / 127)^2 - 1), amp_veltrack t = 0.73 (model.sfz_gain). */
    double sfzGain (double velocity) noexcept
    {
        const double v = std::min (std::max (velocity, 1.0e-3), 127.0) / 127.0;
        return 1.0 + 0.73 * (v * v - 1.0);
    }

    double wrapPi (double x) noexcept
    {
        while (x > kPi) x -= 2.0 * kPi;
        while (x <= -kPi) x += 2.0 * kPi;
        return x;
    }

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
    glob = Glob{};
    strk = Strk{};
    rels = Rels{};
    pedl = Pedl{};
    harm = Harm{};
    xfad = Xfad{};
    if (src == nullptr || size == 0)
        return;
    bytes.assign (src, src + size);
    valid = parse();
    poleBands.clear();
    companions.clear();
    modeAmps.clear();
    strikeCentreAmps.clear();
    crossfadeMemo.clear();
    relAtomList.clear();
    harmAtomList.clear();
    relLocalList.clear();
    harmLocalList.clear();
    pedalModeList.clear();
    if (valid)
        derive();
    if (! valid)
    {
        anchors.clear();
        bytes.clear();
        creditText.clear();
        glob = Glob{};
        strk = Strk{};
        rels = Rels{};
        pedl = Pedl{};
        harm = Harm{};
        xfad = Xfad{};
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

    enum { HEAD, KEYS, STRG, GLOB, STRK, RELS, PEDL, HARM, XFAD, META, kTags };
    static const char* const names[kTags] = { "HEAD", "KEYS", "STRG", "GLOB", "STRK", "RELS", "PEDL", "HARM", "XFAD", "META" };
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
        top.skip (len);                                  // unknown tags are skipped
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
        if (! k.ok || a.key > 127 || (std::size_t) a.modes > kMaxModesPerAnchor || (std::size_t) a.strikeModes > kMaxModesPerAnchor
            || ! (a.f1 > 0.0f) || ! std::isfinite (a.f1)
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

    // GLOB and STRK (optional sections; a malformed one invalidates the blob)
    glob = Glob{};
    strk = Strk{};
    if (spans[GLOB].present && ! parseGlob (spans[GLOB].p, spans[GLOB].n, (std::size_t) (spans[GLOB].p - d)))
        return false;
    if (spans[STRK].present)
    {
        if (! parseStrk (spans[STRK].p, spans[STRK].n, (std::size_t) (spans[STRK].p - d)))
            return false;
    }
    else
    {
        for (const auto& a : anchors)
            if (a.strikeModes > 0)
                return false;                           // KEYS counts strike modes the file does not hold
    }

    // RELS and PEDL (optional; RELS names GLOB poles, so it is read after GLOB)
    rels = Rels{};
    pedl = Pedl{};
    if (spans[RELS].present && ! parseRels (spans[RELS].p, spans[RELS].n, (std::size_t) (spans[RELS].p - d)))
        return false;
    if (spans[PEDL].present && ! parsePedl (spans[PEDL].p, spans[PEDL].n, (std::size_t) (spans[PEDL].p - d)))
        return false;
    harm = Harm{};
    if (spans[HARM].present && ! parseHarm (spans[HARM].p, spans[HARM].n, (std::size_t) (spans[HARM].p - d)))
        return false;
    xfad = Xfad{};
    if (spans[XFAD].present && ! parseXfad (spans[XFAD].p, spans[XFAD].n, (std::size_t) (spans[XFAD].p - d)))
        return false;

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

bool PianoModel::parseXfad (const std::uint8_t* p, std::size_t n, std::size_t at) noexcept
{
    // blob.py XFAD: u32 anchors A (0: empty); if A > 0: u8 pairs (15), u8 windows (2), u8 bands (27), u8 0,
    // f32 window seconds, f32 band 0's lower edge (Hz), then per anchor x pair x window x band: i16, i16, i16.
    Reader r { p, n };
    const std::uint32_t count = r.u32();
    if (! r.ok)
        return false;
    if (count == 0)
        return n == 4;
    const std::uint32_t pairs = r.u8(), windows = r.u8(), bands = r.u8();
    r.u8();
    const float seconds = r.f32(), low = r.f32();
    constexpr std::size_t header = 16;
    if (! r.ok || count != (std::uint32_t) anchors.size() || pairs != (std::uint32_t) kXfadPairs
        || windows != (std::uint32_t) kXfadWindows || bands != (std::uint32_t) kCrossfadeBands
        || seconds != (float) kCrossfadeSeconds || low != (float) kCrossfadeBandLow
        || n != header + (std::size_t) count * kXfadPairs * kXfadWindows * kCrossfadeBands * kXfadRecord)
        return false;
    xfad.at = at + header;
    return true;
}

bool PianoModel::crossfadeGram (int a, int pair, int window, int band, double& gaa, double& gbb, double& gab) const noexcept
{
    gaa = gbb = gab = 0.0;
    if (! inRange (a) || xfad.at == 0 || pair < 0 || pair >= kXfadPairs || window < 0 || window >= kXfadWindows
        || band < 0 || band >= kCrossfadeBands)
        return false;
    const std::size_t at = xfad.at + ((((std::size_t) a * kXfadPairs + (std::size_t) pair) * kXfadWindows + (std::size_t) window)
                                      * kCrossfadeBands + (std::size_t) band) * kXfadRecord;
    const int qa = readI16 (at), qb = readI16 (at + 2), qr = readI16 (at + 4);
    gaa = qa == -32768 ? 0.0 : std::pow (10.0, (double) qa / 1000.0);
    gbb = qb == -32768 ? 0.0 : std::pow (10.0, (double) qb / 1000.0);
    gab = (double) qr / 32767.0 * std::sqrt (gaa * gbb);
    return true;
}

bool PianoModel::parseGlob (const std::uint8_t* p, std::size_t n, std::size_t at) noexcept
{
    // blob.py GLOB: u32 P; if P > 0: u32 NB, u8 form, u8 reference layer, u16 stored layers S, f32 edges [NB + 1],
    // per pole (f32 freq, f32 decay, u8 band, u8 kind), u8 layers [S], per anchor x S x 2 x P (i16, i16),
    // rank1 only: per anchor 16 x NB i16 band gains.
    Reader r { p, n };
    const std::uint32_t poles = r.u32();
    if (! r.ok)
        return false;
    if (poles == 0)
        return n == 4;
    constexpr std::uint32_t kMaxPoles = 1u << 16, kMaxBands = 256;   // bounds against corrupt counts only
    const std::uint32_t bands = r.u32(), form = r.u8(), ref = r.u8(), stored = r.u16();
    if (! r.ok || poles > kMaxPoles || bands == 0 || bands > kMaxBands || form > 1 || ref < 1 || ref > (std::uint32_t) kLayers
        || stored < 1 || stored > (std::uint32_t) kLayers || (form == (std::uint32_t) kBodyRank1 && stored != 1))
        return false;
    const std::size_t nA = anchors.size();
    std::size_t expect = 12 + 4 * ((std::size_t) bands + 1) + 10 * (std::size_t) poles + stored
                       + nA * stored * 2 * (std::size_t) poles * 4;
    if (form == (std::uint32_t) kBodyRank1)
        expect += nA * (std::size_t) kLayers * bands * 2;
    if (n != expect)
        return false;
    r.skip (4 * ((std::size_t) bands + 1));
    const std::size_t poleAt = at + r.pos;
    for (std::uint32_t i = 0; i < poles; ++i)
    {
        const float f = r.f32(), s = r.f32();
        const std::uint32_t band = r.u8(), kind = r.u8();
        if (! (std::isfinite (f) && f > 0.0f && f < 1.0e5f && std::isfinite (s) && s >= 0.0f && s < 1.0e5f)
            || band >= bands || kind > (std::uint32_t) kBodyNoiseFloor)
            return false;
    }
    int previous = 0;
    for (std::uint32_t i = 0; i < stored; ++i)
    {
        const int l = (int) r.u8();
        if (l < 1 || l > kLayers || l <= previous)
            return false;
        glob.layers[i] = previous = l;
    }
    if (form == (std::uint32_t) kBodyRank1 && glob.layers[0] != (int) ref)
        return false;
    glob.poleAt = poleAt;
    glob.ampAt = at + r.pos;
    glob.gainAt = glob.ampAt + nA * stored * 2 * (std::size_t) poles * 4;
    glob.poles = (int) poles;
    glob.bands = (int) bands;
    glob.form = (int) form;
    glob.refLayer = (int) ref;
    glob.stored = (int) stored;
    glob.refStored = 0;
    for (int i = 0; i < glob.stored; ++i)
        if (glob.layers[i] == glob.refLayer)
            glob.refStored = i;
    return r.ok;
}

bool PianoModel::parseStrk (const std::uint8_t* p, std::size_t n, std::size_t at) noexcept
{
    // blob.py STRK: u32 M; if M > 0: u8 S, u8 layers [S], u16 0, f32 pre, f32 step, then per anchor in KEYS order
    // its KEYS count of modes (f32 freq, f32 decay, u8 delay steps, u8 kind, S x 2 x (i16, i16)).
    Reader r { p, n };
    const std::uint32_t total = r.u32();
    if (! r.ok)
        return false;
    std::size_t counted = 0;
    for (const auto& a : anchors)
        counted += (std::size_t) a.strikeModes;
    if (counted != (std::size_t) total)
        return false;
    if (total == 0)
        return n == 4;
    const std::uint32_t stored = r.u8();
    if (! r.ok || stored < 1 || stored > (std::uint32_t) kLayers)
        return false;
    int previous = 0;
    for (std::uint32_t i = 0; i < stored; ++i)
    {
        const int l = (int) r.u8();
        if (l < 1 || l > kLayers || l <= previous)
            return false;
        strk.layers[i] = previous = l;
    }
    r.u16();
    const float pre = r.f32(), step = r.f32();
    const std::size_t record = 10 + 8 * (std::size_t) stored;
    if (! r.ok || ! (std::isfinite (pre) && pre >= 0.0f && pre < 1.0f && std::isfinite (step) && step > 0.0f && step < 1.0f)
        || n != 4 + 1 + (std::size_t) stored + 10 + (std::size_t) total * record)
        return false;
    // pre and step are decimal values (2 ms, 0.25 ms) written through f32: back to the nanosecond, so the start
    // times agree with the analysis' float64 ones.
    strk.pre = std::round ((double) pre * 1.0e9) * 1.0e-9;
    strk.step = std::round ((double) step * 1.0e9) * 1.0e-9;
    strk.stored = (int) stored;
    strk.record = record;
    std::size_t pos = at + r.pos;
    for (auto& a : anchors)
    {
        a.strkOffset = pos;
        for (int i = 0; i < a.strikeModes; ++i)
        {
            const float f = readF32 (pos), s = readF32 (pos + 4);
            if (! (std::isfinite (f) && f > 0.0f && f < 1.0e5f && std::isfinite (s) && s >= 0.0f && s < 1.0e5f))
                return false;
            pos += record;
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
    if (! modeOk (a, m) || layer < 0 || layer >= kLayers || channel < 0 || channel >= kChannels)
        return { 0.0f, 0.0f };
    const std::size_t at = ((anchors[(size_t) a].modeIndex + (std::size_t) m) * kLayers + (std::size_t) layer) * kChannels
                         + (std::size_t) channel;
    if (at < modeAmps.size())
        return modeAmps[at];
    return computeAmplitude (a, m, layer, channel);
}

std::complex<float> PianoModel::computeAmplitude (int a, int m, int layer, int channel) const noexcept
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
        b.scale = (float) (sfzGain (v) / sfzGain (c0));   // below layer 1: the SFZ's velocity gain re its centre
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
    // Shortest arc; with a silent side model.py's angle(A1 conj(A0)) is 0, so the phase stays arg A0 (0 if silent).
    double dphi = s0 || s1 ? 0.0 : ph1 - ph0;
    while (dphi > kPi) dphi -= 2.0 * kPi;
    while (dphi <= -kPi) dphi += 2.0 * kPi;
    const double ph = ph0 + w1 * dphi;
    const double mag = std::pow (10.0, db / 20.0);
    return { (float) (mag * std::cos (ph)), (float) (mag * std::sin (ph)) };
}

//==============================================================================
bool PianoModel::bodyDbPhase (int a, int i, int ch, int p, double& db, double& phase) const noexcept
{
    db = -1000.0;
    phase = 0.0;
    if (! inRange (a) || ! bodyOk (p) || i < 0 || i >= glob.stored || ch < 0 || ch >= kChannels)
        return false;
    const std::size_t at = glob.ampAt + ((((std::size_t) a * (std::size_t) glob.stored + (std::size_t) i) * kChannels
                                          + (std::size_t) ch) * (std::size_t) glob.poles + (std::size_t) p) * 4;
    const std::int16_t q = readI16 (at);
    if (q == kSilent)
        return false;
    db = (double) q * (double) magStepDb;
    phase = (double) readI16 (at + 2) * kPi / 32768.0;
    return true;
}

float PianoModel::bodyBandGainDb (int a, int l, int band) const noexcept
{
    if (! inRange (a) || glob.form != kBodyRank1 || glob.poles == 0 || l < 0 || l >= kLayers || band < 0 || band >= glob.bands)
        return 0.0f;
    const std::size_t at = glob.gainAt + (((std::size_t) a * kLayers + (std::size_t) l) * (std::size_t) glob.bands + (std::size_t) band) * 2;
    return (float) readI16 (at) * magStepDb;
}

PianoModel::BodyBlend PianoModel::bodyBlend (float velocity) const noexcept
{
    BodyBlend b;
    if (! valid || glob.poles == 0)
        return b;
    const float v = std::isfinite (velocity) ? velocity : 0.0f;
    // rank1: the band gains blend over the 16 layer centres; the free forms over the stored layers' centres.
    const bool rank1 = glob.form == kBodyRank1;
    const int count = rank1 ? kLayers : glob.stored;
    auto centre = [&] (int i) noexcept { return (float) centres[(rank1 ? i + 1 : glob.layers[i]) - 1]; };
    if (v <= centre (0))
    {
        // below the first stored centre: x v / v_first down to layer 1's centre, the SFZ's gain below it (model.py)
        const float c0 = (float) centres[0];
        b.scale = v >= c0 ? v / centre (0) : (float) (c0 / centre (0) * sfzGain (v) / sfzGain (c0));
        return b;
    }
    if (count == 1 || v >= centre (count - 1))
    {
        b.index[0] = count - 1;
        return b;
    }
    int j = 0;                                           // centre (j) <= v < centre (j + 1)
    while (j + 2 < count && centre (j + 1) <= v)
        ++j;
    b.index[0] = j;
    if (v == centre (j))
        return b;
    const float w = (v - centre (j)) / (centre (j + 1) - centre (j));
    b.count = 2;
    b.index[1] = j + 1;
    b.weight[0] = 1.0f - w;
    b.weight[1] = w;
    return b;
}

void PianoModel::bodyGainsDb (int a, const BodyBlend& b, float* out) const noexcept
{
    if (glob.form != kBodyRank1 || out == nullptr)
        return;
    const float below = b.scale != 1.0f ? 20.0f * std::log10 (b.scale) : 0.0f;
    for (int band = 0; band < glob.bands; ++band)
        out[band] = b.count == 1 ? bodyBandGainDb (a, b.index[0], band) + below
                                 : b.weight[0] * bodyBandGainDb (a, b.index[0], band) + b.weight[1] * bodyBandGainDb (a, b.index[1], band);
}

bool PianoModel::bodyLogAmplitude (int a, int p, int ch, const BodyBlend& b, const float* bandGainDb,
                                   float& logMag, float& phase) const noexcept
{
    constexpr double kLn10Over20 = 0.11512925464970228;   // ln(10) / 20
    constexpr double kSilentLog = -690.7755278982137;     // ln(1e-300): a silent side, as model.py's floor
    logMag = 0.0f;
    phase = 0.0f;
    double db0 = 0, ph0 = 0;
    const bool floorPole = bodyKind (p) == kBodyNoiseFloor;
    if (glob.form == kBodyRank1 || floorPole)
    {
        // rank1: the reference row x the band gain; noise-floor poles: the reference row at every velocity.
        if (! bodyDbPhase (a, glob.form == kBodyRank1 ? 0 : glob.refStored, ch, p, db0, ph0))
            return false;
        double lm = db0 * kLn10Over20;
        if (! floorPole && bandGainDb != nullptr)
            lm += (double) bandGainDb[bodyBand (p)] * kLn10Over20;
        logMag = (float) lm;
        phase = (float) ph0;
        return true;
    }
    if (b.count == 1)
    {
        if (! bodyDbPhase (a, b.index[0], ch, p, db0, ph0))
            return false;
        logMag = (float) (db0 * kLn10Over20 + std::log ((double) b.scale));
        phase = (float) ph0;
        return true;
    }
    double db1 = 0, ph1 = 0;
    const bool s0 = ! bodyDbPhase (a, b.index[0], ch, p, db0, ph0);
    const bool s1 = ! bodyDbPhase (a, b.index[1], ch, p, db1, ph1);
    if (s0 && s1)
        return false;
    const double l0 = s0 ? kSilentLog : db0 * kLn10Over20, l1 = s1 ? kSilentLog : db1 * kLn10Over20;
    const double w1 = (double) b.weight[1];
    // Shortest arc; with a silent side model.py's angle(A1 conj(A0)) is 0, so the phase stays arg A0 (0 if silent).
    double dphi = s0 || s1 ? 0.0 : ph1 - ph0;
    while (dphi > kPi) dphi -= 2.0 * kPi;
    while (dphi <= -kPi) dphi += 2.0 * kPi;
    logMag = (float) ((1.0 - w1) * l0 + w1 * l1);
    phase = (float) (ph0 + w1 * dphi);
    return true;
}

void PianoModel::bodyLogAmplitudes (int a, const int* poles, int count, const BodyBlend& b, const float* bandGainDb,
                                    float* logMag, float* phase, std::uint8_t* ok) const noexcept
{
    // The free forms read straight from the anchor's rows, with bodyLogAmplitude()'s and bodyDbPhase()'s arithmetic (the
    // same values); rank1, noise-floor poles and anything out of range per pole through bodyLogAmplitude().
    constexpr double kLn10Over20 = 0.11512925464970228;   // as bodyLogAmplitude()
    constexpr double kSilentLog = -690.7755278982137;
    const bool rows = inRange (a) && glob.form != kBodyRank1 && b.index[0] >= 0 && b.index[0] < glob.stored
                      && (b.count == 1 || (b.count == 2 && b.index[1] >= 0 && b.index[1] < glob.stored));
    const double logScale = b.count == 1 ? std::log ((double) b.scale) : 0.0;
    const double w1 = (double) b.weight[1];
    for (int i = 0; i < count; ++i)
    {
        const int p = poles[i];
        if (! rows || ! bodyOk (p) || bodyKind (p) == kBodyNoiseFloor)
        {
            const bool l = bodyLogAmplitude (a, p, 0, b, bandGainDb, logMag[2 * i], phase[2 * i]);
            const bool r = bodyLogAmplitude (a, p, 1, b, bandGainDb, logMag[2 * i + 1], phase[2 * i + 1]);
            ok[i] = (std::uint8_t) ((l ? 1 : 0) | (r ? 2 : 0));
            continue;
        }
        std::uint8_t flags = 0;
        for (int ch = 0; ch < kChannels; ++ch)
        {
            float& lm = logMag[2 * i + ch];
            float& ph = phase[2 * i + ch];
            lm = 0.0f;
            ph = 0.0f;
            auto read = [&] (int layer, double& db, double& phi) noexcept
            {
                db = -1000.0;
                phi = 0.0;
                const std::uint8_t* const at = bytes.data() + glob.ampAt
                    + ((((std::size_t) a * (std::size_t) glob.stored + (std::size_t) layer) * kChannels + (std::size_t) ch)
                       * (std::size_t) glob.poles + (std::size_t) p) * 4;
                const auto q = (std::int16_t) (std::uint16_t) ((std::uint32_t) at[0] | ((std::uint32_t) at[1] << 8));   // readI16
                if (q == kSilent)
                    return false;
                db = (double) q * (double) magStepDb;
                phi = (double) (std::int16_t) (std::uint16_t) ((std::uint32_t) at[2] | ((std::uint32_t) at[3] << 8)) * kPi / 32768.0;
                return true;
            };
            double db0, ph0;
            const bool ok0 = read (b.index[0], db0, ph0);
            if (b.count == 1)
            {
                if (! ok0)
                    continue;
                lm = (float) (db0 * kLn10Over20 + logScale);
                ph = (float) ph0;
                flags |= (std::uint8_t) (1 << ch);
                continue;
            }
            double db1, ph1;
            const bool s0 = ! ok0;
            const bool s1 = ! read (b.index[1], db1, ph1);
            if (s0 && s1)
                continue;
            const double l0 = s0 ? kSilentLog : db0 * kLn10Over20, l1 = s1 ? kSilentLog : db1 * kLn10Over20;
            double dphi = s0 || s1 ? 0.0 : ph1 - ph0;
            while (dphi > kPi) dphi -= 2.0 * kPi;
            while (dphi <= -kPi) dphi += 2.0 * kPi;
            lm = (float) ((1.0 - w1) * l0 + w1 * l1);
            ph = (float) (ph0 + w1 * dphi);
            flags |= (std::uint8_t) (1 << ch);
        }
        ok[i] = flags;
    }
}

//==============================================================================
std::complex<float> PianoModel::strikeAmplitude (int a, int i, int l, int ch) const noexcept
{
    if (! strikeOk (a, i) || l < 0 || l >= strk.stored || ch < 0 || ch >= kChannels)
        return { 0.0f, 0.0f };
    const std::size_t at = strikeBase (a, i) + 10 + (std::size_t) (l * kChannels + ch) * 4;
    const std::int16_t q = readI16 (at);
    if (q == kSilent)
        return { 0.0f, 0.0f };
    const double mag = std::pow (10.0, (double) q * (double) magStepDb / 20.0);
    const double ph = (double) readI16 (at + 2) * kPi / 32768.0;
    return { (float) (mag * std::cos (ph)), (float) (mag * std::sin (ph)) };
}

PianoModel::StrikeBlend PianoModel::strikeBlend (float velocity) const noexcept
{
    StrikeBlend b;
    if (! valid || strk.stored == 0)
    {
        b.weight[0] = 0.0f;
        return b;
    }
    const float v = std::isfinite (velocity) ? velocity : 0.0f;
    for (int l = 0; l < kLayers; ++l)
        if (v == (float) centres[l])
            b.centre = l;   // H1e: the same blend as at that centre (strikeAmplitudeAt's table)
    auto centre = [&] (int i) noexcept { return (float) centres[strk.layers[i] - 1]; };
    const int count = strk.stored;
    if (v <= centre (0))
    {
        b.weight[0] = (float) (sfzGain (v) / sfzGain (centre (0)));   // below layer 1, as the strings
        return b;
    }
    if (count == 1 || v >= centre (count - 1))
    {
        b.index[0] = count - 1;
        return b;
    }
    int j = 0;
    while (j + 2 < count && centre (j + 1) <= v)
        ++j;
    const float w = (v - centre (j)) / (centre (j + 1) - centre (j));
    b.index[0] = j;
    b.weight[0] = 1.0f - w;
    if (w > 0.0f)
    {
        b.count = 2;
        b.index[1] = j + 1;
        b.weight[1] = w;
    }
    return b;
}

std::complex<float> PianoModel::strikeAmplitudeAt (int a, int i, const StrikeBlend& b, int ch) const noexcept
{
    if (strikeOk (a, i) && b.centre >= 0 && b.centre < kLayers && ch >= 0 && ch < kChannels)
    {
        const std::size_t at = ((anchors[(size_t) a].strikeIndex + (std::size_t) i) * kLayers + (std::size_t) b.centre) * kChannels
                             + (std::size_t) ch;
        if (at < strikeCentreAmps.size())
            return strikeCentreAmps[at];
    }
    return computeStrikeAmplitudeAt (a, i, b, ch);
}

std::complex<float> PianoModel::computeStrikeAmplitudeAt (int a, int i, const StrikeBlend& b, int ch) const noexcept
{
    if (b.count == 1)
        return strikeAmplitude (a, i, b.index[0], ch) * b.weight[0];
    // The rule of every class (model.py strike_modes): log-magnitude linear and the shortest arc in the anchor's common
    // frame. K is stored at each mode's own start t_l = onset_l - pre + delay, which moves with the onset, so in closed
    // form |B(v)| = |B_j|^(1-a) |B_j+1|^a and arg B(v) = arg B_j + a (wrap(arg B_j+1 - arg B_j - w dt) + w dt),
    // w = 2 pi f, dt = onset_j+1 - onset_j.
    const std::complex<float> b0 = strikeAmplitude (a, i, b.index[0], ch);
    const std::complex<float> b1 = strikeAmplitude (a, i, b.index[1], ch);
    const bool s0 = std::norm (b0) <= 0.0f, s1 = std::norm (b1) <= 0.0f;
    if (s0 && s1)
        return { 0.0f, 0.0f };
    constexpr double kSilentLog = -690.7755278982137;     // ln(1e-300), as model.py's floor
    const double w1 = (double) b.weight[1];
    const double l0 = s0 ? kSilentLog : std::log ((double) std::abs (b0));
    const double l1 = s1 ? kSilentLog : std::log ((double) std::abs (b1));
    const double ph0 = s0 ? 0.0 : (double) std::arg (b0);
    const double wdt = 2.0 * kPi * (double) strikeFreq (a, i)
                     * ((double) onset (a, strk.layers[b.index[1]] - 1) - (double) onset (a, strk.layers[b.index[0]] - 1));
    const double d = (s0 || s1 ? 0.0 : wrapPi ((double) std::arg (b1) - ph0 - wdt)) + wdt;
    const double mag = std::exp ((1.0 - w1) * l0 + w1 * l1);
    const double ph = ph0 + w1 * d;
    return { (float) (mag * std::cos (ph)), (float) (mag * std::sin (ph)) };
}

//==============================================================================
bool PianoModel::parseRels (const std::uint8_t* p, std::size_t n, std::size_t at) noexcept
{
    // blob.py RELS: u32 K; if K > 0: u8 first, u8 first undamped, u8 E, u8 0, f32 split, volume, release veltrack,
    // note veltrack, age dB/s, start step (s), f32 extras [E]; K x 16-byte key records (the last u16 is the source
    // recording's length in ms, for audit_blob); the atoms (12 bytes) and local modes (18 bytes) of every key in key
    // order.
    Reader r { p, n };
    const std::uint32_t K = r.u32();
    if (! r.ok)
        return false;
    if (K == 0)
        return n == 4;
    Rels x;
    x.keys = (int) K;
    x.firstKey = (int) r.u8();
    x.firstUndamped = (int) r.u8();
    x.extras = (int) r.u8();
    r.u8();
    x.split = r.f32();
    x.rule.volumeDb = r.f32();
    x.rule.releaseVeltrack = r.f32();
    x.rule.noteVeltrack = r.f32();
    x.rule.ageDbPerSecond = r.f32();
    x.step = (double) r.f32();
    if (! r.ok || K > (std::uint32_t) kMaxRelKeys || x.firstKey + x.keys > kMaxRelKeys || x.extras > kMaxExtras
        || x.firstUndamped < x.firstKey || ! (x.split > 0.0f && x.split < 1.0e5f)
        || ! (std::isfinite (x.rule.volumeDb) && std::abs (x.rule.volumeDb) < 200.0f)
        || ! (x.rule.releaseVeltrack >= 0.0f && x.rule.releaseVeltrack < 1.0f)
        || ! (x.rule.noteVeltrack >= 0.0f && x.rule.noteVeltrack < 1.0f)
        || ! (x.rule.ageDbPerSecond >= 0.0f && x.rule.ageDbPerSecond < 1000.0f)
        || ! (x.step > 0.0 && x.step < 1.0))
        return false;
    for (int e = 0; e < x.extras; ++e)
    {
        x.extra[e] = r.f32();
        if (! (x.extra[e] > 0.0f && x.extra[e] < 1.0e5f))
            return false;
    }
    std::size_t atoms = 0, locals = 0;
    for (int k = 0; k < x.keys; ++k)
    {
        x.damp[k][0] = r.f32();
        x.damp[k][1] = r.f32();
        const std::uint32_t na = r.u32(), nl = r.u16();
        x.sourceMs[k] = (int) r.u16();
        if (! r.ok || na > kMaxModesPerAnchor || nl > kMaxModesPerAnchor
            || ! (x.damp[k][0] >= 0.0f && x.damp[k][0] < 1.0e4f) || ! (x.damp[k][1] >= 0.0f && x.damp[k][1] < 1.0e4f))
            return false;
        x.atoms[k] = (int) na;
        x.locals[k] = (int) nl;
        atoms += na;
        locals += nl;
    }
    if (r.pos + atoms * kRelAtomRecord + locals * kRelModeRecord != n)
        return false;
    std::size_t pos = at + r.pos;
    for (int k = 0; k < x.keys; ++k)
    {
        x.atomAt[k] = pos;
        int lastStart = 0;
        for (int i = 0; i < x.atoms[k]; ++i, pos += kRelAtomRecord)
        {
            // PianoBody walks a key's atoms in start order.
            const int pole = (int) bytes[pos] | ((int) bytes[pos + 1] << 8), start = (int) bytes[pos + 2];
            if (pole >= glob.poles || (int) bytes[pos + 3] > x.extras || start < lastStart)
                return false;
            lastStart = start;
        }
    }
    for (int k = 0; k < x.keys; ++k)
    {
        x.localAt[k] = pos;
        for (int i = 0; i < x.locals[k]; ++i, pos += kRelModeRecord)
        {
            const float f = readF32 (pos), s = readF32 (pos + 4);
            if (! (std::isfinite (f) && f > 0.0f && f < 1.0e5f && std::isfinite (s) && s >= 0.0f && s < 1.0e5f))
                return false;
        }
    }
    rels = x;
    return true;
}

bool PianoModel::parsePedl (const std::uint8_t* p, std::size_t n, std::size_t at) noexcept
{
    // blob.py PEDL: u32 T; if T > 0: f32 start step (s), T x (u8 kind, u8 variant, u16 modes, f32 volume dB, f32 source
    // seconds, for audit_blob), then every table's modes (18 bytes, RELS's local-mode record) in table order.
    Reader r { p, n };
    const std::uint32_t T = r.u32();
    if (! r.ok)
        return false;
    if (T == 0)
        return n == 4;
    Pedl x;
    x.tables = (int) T;
    x.step = (double) r.f32();
    if (! r.ok || T > (std::uint32_t) kMaxPedalTables || ! (x.step > 0.0 && x.step < 1.0))
        return false;
    std::size_t total = 0;
    for (int t = 0; t < x.tables; ++t)
    {
        x.kind[t] = (int) r.u8();
        x.variant[t] = (int) r.u8();
        x.modes[t] = (int) r.u16();
        x.volumeDb[t] = r.f32();
        const float seconds = r.f32();
        if (! r.ok || (x.kind[t] != kPedalDown && x.kind[t] != kPedalUp) || (std::size_t) x.modes[t] > kMaxModesPerAnchor
            || ! (std::isfinite (x.volumeDb[t]) && std::abs (x.volumeDb[t]) < 200.0f) || ! (seconds >= 0.0f && seconds < 1.0e4f))
            return false;
        total += (std::size_t) x.modes[t];
    }
    if (r.pos + total * kRelModeRecord != n)
        return false;
    std::size_t pos = at + r.pos;
    for (int t = 0; t < x.tables; ++t)
    {
        x.modeAt[t] = pos;
        for (int i = 0; i < x.modes[t]; ++i, pos += kRelModeRecord)
        {
            const float f = readF32 (pos), s = readF32 (pos + 4);
            if (! (std::isfinite (f) && f > 0.0f && f < 1.0e5f && std::isfinite (s) && s >= 0.0f && s < 1.0e5f))
                return false;
        }
    }
    pedl = x;
    return true;
}

std::complex<float> PianoModel::ampAt (std::size_t at) const noexcept
{
    const std::int16_t q = readI16 (at);
    if (q == kSilent)
        return { 0.0f, 0.0f };
    const double mag = std::pow (10.0, (double) q * (double) magStepDb / 20.0);
    const double ph = (double) readI16 (at + 2) * kPi / 32768.0;
    return { (float) (mag * std::cos (ph)), (float) (mag * std::sin (ph)) };
}

PianoModel::ReleaseMode PianoModel::modeRecord (std::size_t at) const noexcept
{
    ReleaseMode m;
    m.freq = readF32 (at);
    m.decay = readF32 (at + 4);
    m.startSteps = (int) bytes[at + 8] | ((int) bytes[at + 9] << 8);
    m.amp[0] = ampAt (at + 10);
    m.amp[1] = ampAt (at + 14);
    return m;
}

float PianoModel::damperRate (int key, float hz) const noexcept
{
    if (! relKeyOk (key))
        return -1.0f;
    return rels.damp[key - rels.firstKey][hz < rels.split ? 0 : 1];
}

PianoModel::ReleaseRule PianoModel::releaseRule() const noexcept
{
    return hasRelease() ? rels.rule : ReleaseRule{};
}

PianoModel::ReleaseAtom PianoModel::releaseAtom (int key, int i) const noexcept
{
    if (! relKeyOk (key) || i < 0 || i >= rels.atoms[key - rels.firstKey])
        return {};
    return relAtomList[relAtomBase[key - rels.firstKey] + (std::size_t) i];
}

PianoModel::ReleaseMode PianoModel::releaseLocal (int key, int i) const noexcept
{
    if (! relKeyOk (key) || i < 0 || i >= rels.locals[key - rels.firstKey])
        return {};
    return relLocalList[relLocalBase[key - rels.firstKey] + (std::size_t) i];
}

PianoModel::ReleaseMode PianoModel::pedalMode (int t, int i) const noexcept
{
    if (! pedlOk (t) || i < 0 || i >= pedl.modes[t])
        return {};
    return pedalModeList[pedalModeBase[t] + (std::size_t) i];
}

int PianoModel::maxReleaseAtoms() const noexcept
{
    int m = 0;
    for (int k = 0; hasRelease() && k < rels.keys; ++k)
        m = std::max (m, rels.atoms[k]);
    return m;
}

int PianoModel::maxReleaseLocals() const noexcept
{
    int m = 0;
    for (int k = 0; hasRelease() && k < rels.keys; ++k)
        m = std::max (m, rels.locals[k]);
    return m;
}

int PianoModel::maxPedalModes() const noexcept
{
    int m = 0;
    for (int t = 0; t < pedalTables(); ++t)
        m = std::max (m, pedl.modes[t]);
    return m;
}

//==============================================================================
// HARM (B18): the release string resonance.
bool PianoModel::parseHarm (const std::uint8_t* p, std::size_t n, std::size_t at) noexcept
{
    // blob.py HARM: u32 T; if T > 0: f32 start step (s), f32 note veltrack, u8 E, 3 x u8 0, f32 extras [E]; T x 24-byte
    // table records (u8 set, zone, lokey, hikey, lovel, hivel, u16 source ms for audit_blob, f32 volume dB, amp_veltrack,
    // rt_decay dB/s, u16 atoms, u16 local modes); then the atoms (12 bytes) and local modes (18 bytes) of every table
    // in table order, as RELS's.
    Reader r { p, n };
    const std::uint32_t T = r.u32();
    if (! r.ok)
        return false;
    if (T == 0)
        return n == 4;
    Harm x;
    x.tables = (int) T;
    x.step = (double) r.f32();
    x.noteVeltrack = r.f32();
    x.extras = (int) r.u8();
    r.skip (3);
    if (! r.ok || T > (std::uint32_t) kMaxHarmTables || x.extras > kMaxExtras || ! (x.step > 0.0 && x.step < 1.0)
        || ! (x.noteVeltrack >= 0.0f && x.noteVeltrack < 1.0f))
        return false;
    for (int e = 0; e < x.extras; ++e)
    {
        x.extra[e] = r.f32();
        if (! (x.extra[e] > 0.0f && x.extra[e] < 1.0e5f))
            return false;
    }
    std::size_t atoms = 0, locals = 0;
    for (int t = 0; t < x.tables; ++t)
    {
        x.set[t] = (int) r.u8();
        x.zone[t] = (int) r.u8();
        x.lokey[t] = (int) r.u8();
        x.hikey[t] = (int) r.u8();
        x.lovel[t] = (int) r.u8();
        x.hivel[t] = (int) r.u8();
        x.sourceMs[t] = (int) r.u16();
        x.rule[t].volumeDb = r.f32();
        x.rule[t].veltrack = r.f32();
        x.rule[t].ageDbPerSecond = r.f32();
        x.atoms[t] = (int) r.u16();
        x.locals[t] = (int) r.u16();
        if (! r.ok || x.set[t] > kHarmV3 || x.lokey[t] > x.hikey[t] || x.hikey[t] > 127 || x.lovel[t] > x.hivel[t]
            || x.hivel[t] > 127 || ! (std::isfinite (x.rule[t].volumeDb) && std::abs (x.rule[t].volumeDb) < 200.0f)
            || ! (x.rule[t].veltrack >= 0.0f && x.rule[t].veltrack < 1.0f)
            || ! (x.rule[t].ageDbPerSecond >= 0.0f && x.rule[t].ageDbPerSecond < 1000.0f)
            || (std::size_t) x.atoms[t] > kMaxModesPerAnchor || (std::size_t) x.locals[t] > kMaxModesPerAnchor)
            return false;
        atoms += (std::size_t) x.atoms[t];
        locals += (std::size_t) x.locals[t];
    }
    if (r.pos + atoms * kRelAtomRecord + locals * kRelModeRecord != n)
        return false;
    std::size_t pos = at + r.pos;
    for (int t = 0; t < x.tables; ++t)
    {
        x.atomAt[t] = pos;
        int lastStart = 0;
        for (int i = 0; i < x.atoms[t]; ++i, pos += kRelAtomRecord)
        {
            // PianoBody walks a table's atoms in start order.
            const int pole = (int) bytes[pos] | ((int) bytes[pos + 1] << 8), start = (int) bytes[pos + 2];
            if (pole >= glob.poles || (int) bytes[pos + 3] > x.extras || start < lastStart)
                return false;
            lastStart = start;
        }
    }
    for (int t = 0; t < x.tables; ++t)
    {
        x.localAt[t] = pos;
        for (int i = 0; i < x.locals[t]; ++i, pos += kRelModeRecord)
        {
            const float f = readF32 (pos), s = readF32 (pos + 4);
            if (! (std::isfinite (f) && f > 0.0f && f < 1.0e5f && std::isfinite (s) && s >= 0.0f && s < 1.0e5f))
                return false;
        }
    }
    harm = x;
    return true;
}

int PianoModel::harmTablesFor (int key, int velocity, int* out, int max) const noexcept
{
    int count = 0;
    for (int t = 0; t < harmTables() && count < max; ++t)
        if (key >= harm.lokey[t] && key <= harm.hikey[t] && velocity >= harm.lovel[t] && velocity <= harm.hivel[t])
            out[count++] = t;
    return count;
}

PianoModel::ReleaseAtom PianoModel::harmAtom (int t, int i) const noexcept
{
    if (! harmOk (t) || i < 0 || i >= harm.atoms[t])
        return {};
    return harmAtomList[harmAtomBase[t] + (std::size_t) i];
}

PianoModel::ReleaseMode PianoModel::harmLocal (int t, int i) const noexcept
{
    if (! harmOk (t) || i < 0 || i >= harm.locals[t])
        return {};
    return harmLocalList[harmLocalBase[t] + (std::size_t) i];
}

int PianoModel::maxHarmAtoms() const noexcept
{
    int m = 0;
    for (int t = 0; t < harmTables(); ++t)
        m = std::max (m, harm.atoms[t]);
    return m;
}

int PianoModel::maxHarmLocals() const noexcept
{
    int m = 0;
    for (int t = 0; t < harmTables(); ++t)
        m = std::max (m, harm.locals[t]);
    return m;
}

PianoModel::ReleaseAtom PianoModel::atomRecord (std::size_t at, const float* extras) const noexcept
{
    ReleaseAtom a;
    a.pole = (int) bytes[at] | ((int) bytes[at + 1] << 8);
    a.startSteps = (int) bytes[at + 2];
    const int e = (int) bytes[at + 3];
    a.extra = e > 0 ? extras[e - 1] : 0.0f;
    a.amp[0] = ampAt (at + 4);
    a.amp[1] = ampAt (at + 8);
    return a;
}

int PianoModel::maxStrikeModes() const noexcept
{
    int m = 0;
    if (valid)
        for (const auto& a : anchors)
            m = std::max (m, a.strikeModes);
    return m;
}

float PianoModel::onsetAt (int a, const LayerBlend& blend) const noexcept
{
    const float o0 = onset (a, blend.layer[0]);
    if (blend.count == 1)
        return o0;
    return blend.weight[0] * o0 + blend.weight[1] * onset (a, blend.layer[1]);
}

//==============================================================================
// B20: the whole-layer crossfade.
void PianoModel::derive()
{
    poleBands.assign ((std::size_t) std::max (0, glob.poles), 0);
    for (int p = 0; p < glob.poles; ++p)
        poleBands[(std::size_t) p] = (std::uint8_t) crossfadeBand ((double) bodyFreq (p));


    // The strike modes on a class G pole's frequency (model.py g_companions).
    std::vector<double> poles;
    poles.reserve ((std::size_t) glob.poles);
    for (int p = 0; p < glob.poles; ++p)
        poles.push_back ((double) bodyFreq (p));
    std::sort (poles.begin(), poles.end());
    std::size_t total = 0, modeTotal = 0;
    for (auto& a : anchors)
    {
        a.strikeIndex = total;
        total += (std::size_t) a.strikeModes;
        a.modeIndex = modeTotal;
        modeTotal += (std::size_t) a.modes;
    }
    companions.assign (total, 0);
    for (int a = 0; a < numAnchors(); ++a)
        for (int i = 0; i < strikeModeCount (a); ++i)
        {
            const double f = (double) strikeFreq (a, i);
            const auto it = std::lower_bound (poles.begin(), poles.end(), f);
            double near = 1.0e300;
            if (it != poles.end())
                near = std::min (near, std::abs (*it - f));
            if (it != poles.begin())
                near = std::min (near, std::abs (*(it - 1) - f));
            companions[anchors[(size_t) a].strikeIndex + (std::size_t) i] = near <= kCompanionTolerance * f ? 1 : 0;
        }

    // The release tables, decoded from the bytes once (the lookups below copy them).
    for (int k = 0; k < rels.keys && k < kMaxRelKeys; ++k)
    {
        relAtomBase[k] = relAtomList.size();
        for (int i = 0; i < rels.atoms[k]; ++i)
            relAtomList.push_back (atomRecord (rels.atomAt[k] + (std::size_t) i * kRelAtomRecord, rels.extra));
        relLocalBase[k] = relLocalList.size();
        for (int i = 0; i < rels.locals[k]; ++i)
            relLocalList.push_back (modeRecord (rels.localAt[k] + (std::size_t) i * kRelModeRecord));
    }
    for (int t = 0; t < harm.tables && t < kMaxHarmTables; ++t)
    {
        harmAtomBase[t] = harmAtomList.size();
        for (int i = 0; i < harm.atoms[t]; ++i)
            harmAtomList.push_back (atomRecord (harm.atomAt[t] + (std::size_t) i * kRelAtomRecord, harm.extra));
        harmLocalBase[t] = harmLocalList.size();
        for (int i = 0; i < harm.locals[t]; ++i)
            harmLocalList.push_back (modeRecord (harm.localAt[t] + (std::size_t) i * kRelModeRecord));
    }
    for (int t = 0; t < pedl.tables && t < kMaxPedalTables; ++t)
    {
        pedalModeBase[t] = pedalModeList.size();
        for (int i = 0; i < pedl.modes[t]; ++i)
            pedalModeList.push_back (modeRecord (pedl.modeAt[t] + (std::size_t) i * kRelModeRecord));
    }

    // H1e: a strike's lookups, each the exact result of its computation (filled before the tables are read).
    std::vector<std::complex<float>> amps (modeTotal * kLayers * kChannels);
    for (int a = 0; a < numAnchors(); ++a)
        for (int m = 0; m < modeCount (a); ++m)
            for (int l = 0; l < kLayers; ++l)
                for (int ch = 0; ch < kChannels; ++ch)
                    amps[((anchors[(size_t) a].modeIndex + (std::size_t) m) * kLayers + (std::size_t) l) * kChannels + (std::size_t) ch]
                        = computeAmplitude (a, m, l, ch);
    std::vector<std::complex<float>> strikes (total * kLayers * kChannels);
    for (int l = 0; l < kLayers; ++l)
    {
        auto b = strikeBlend ((float) centres[l]);
        b.centre = -1;
        for (int a = 0; a < numAnchors(); ++a)
            for (int i = 0; i < strikeModeCount (a); ++i)
                for (int ch = 0; ch < kChannels; ++ch)
                    strikes[((anchors[(size_t) a].strikeIndex + (std::size_t) i) * kLayers + (std::size_t) l) * kChannels + (std::size_t) ch]
                        = computeStrikeAmplitudeAt (a, i, b, ch);
    }
    std::vector<Crossfade> fades ((std::size_t) numAnchors() * kCrossfadeMemoVelocities);
    for (int a = 0; a < numAnchors(); ++a)
        for (int v = 0; v < kCrossfadeMemoVelocities; ++v)
            fades[(std::size_t) a * kCrossfadeMemoVelocities + (std::size_t) v] = computeCrossfade (a, (float) v);
    modeAmps = std::move (amps);
    strikeCentreAmps = std::move (strikes);
    crossfadeMemo = std::move (fades);
}

double PianoModel::crossfadeArcWeight (double gaa, double gbb, double gab, double a, double kappa) noexcept
{
    if (! (gaa > 0.0 && gbb > 0.0))
        return a;
    constexpr int n = kCrossfadeArcSteps;
    double s[n + 1];
    double previous = 0.0;
    s[0] = 0.0;
    const double dk = kappa / (double) n;
    for (int k = 0; k <= n; ++k)
    {
        const double w = (double) k / (double) n;
        const double p = (1.0 - w) * (1.0 - w) * gaa + w * w * gbb + 2.0 * w * (1.0 - w) * gab;
        const double db = 10.0 * std::log10 (std::max (p, 1.0e-300));
        if (k > 0)
            s[k] = s[k - 1] + std::sqrt ((db - previous) * (db - previous) + dk * dk);
        previous = db;
    }
    if (! (s[n] > 0.0))
        return a;
    // the w at the fraction a of the length, linear between the steps (numpy.interp)
    const double x = a * s[n];
    if (x <= s[0])
        return 0.0;
    if (x >= s[n])
        return 1.0;
    int i = 0;
    while (i + 1 < n && s[i + 1] <= x)
        ++i;
    const double span = s[i + 1] - s[i];
    const double w0 = (double) i / (double) n, w1 = (double) (i + 1) / (double) n;
    return span > 0.0 ? w0 + (x - s[i]) * (w1 - w0) / span : w0;
}

PianoModel::Crossfade PianoModel::crossfade (int a, float velocity) const noexcept
{
    if (inRange (a) && velocity >= 0.0f && velocity < (float) kCrossfadeMemoVelocities && velocity == std::floor (velocity))
    {
        const std::size_t at = (std::size_t) a * kCrossfadeMemoVelocities + (std::size_t) velocity;
        if (at < crossfadeMemo.size())
            return crossfadeMemo[at];
    }
    return computeCrossfade (a, velocity);
}

PianoModel::Crossfade PianoModel::computeCrossfade (int a, float velocity) const noexcept
{
    Crossfade x;
    const auto b = layerBlend (velocity);
    x.layer[0] = b.layer[0];
    x.velocity[0] = std::isfinite (velocity) ? velocity : 0.0f;
    for (int k = 0; k < kCrossfadeBands; ++k)
        x.weight[0][k] = 1.0f;
    if (b.count == 1 || ! inRange (a))
        return x;
    x.count = 2;
    x.layer[1] = b.layer[1];
    x.velocity[0] = (float) centres[b.layer[0]];
    x.velocity[1] = (float) centres[b.layer[1]];
    // the position between the centres (in double, as model.py's)
    const int j = b.layer[0];
    const double pos = std::clamp (((double) velocity - (double) centres[j]) / (double) (centres[b.layer[1]] - centres[j]), 0.0, 1.0);
    const double t = crossfadePosition (pos);
    x.position = t;
    // the pair's Grams, interpolated between the windows from the two onsets at the sound's first instant
    const double kappa = kCrossfadeKappa * (double) (centres[b.layer[1]] - centres[j]);
    for (int k = 0; k < kCrossfadeBands; ++k)
    {
        double a0, b0, c0, a1, b1, c1;
        double w = pos;
        if (crossfadeGram (a, j, 0, k, a0, b0, c0) && crossfadeGram (a, j, 1, k, a1, b1, c1))
            w = crossfadeArcWeight ((1.0 - t) * a0 + t * a1, (1.0 - t) * b0 + t * b1, (1.0 - t) * c0 + t * c1, pos, kappa);
        x.weight[0][k] = (float) (1.0 - w);
        x.weight[1][k] = (float) w;
    }
    return x;
}

} // namespace petrichor
