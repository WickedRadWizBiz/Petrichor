#pragma once

#include <complex>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace petrichor
{

/**
    Piano I's synthesis model: the parameters (poles and complex amplitudes) that
    Tools/hybrid/resynth fits to the Salamander Grand Piano V3 (Yamaha C5, Alexander Holm, CC BY 3.0),
    read from the embedded blob Source/DSP/Data/piano_model.bin. The blob format is documented in
    Tools/hybrid/resynth/blob.py (version 2); this class mirrors it. There is no audio in the blob.

    Parsing happens once, in instance() (call it from prepare(), never on the audio thread) or in load().
    Every lookup afterwards is noexcept and allocation-free. A missing, truncated or corrupt blob leaves
    isValid() false and every lookup returning zeros: the engine then uses its analytic model.

    String classes only so far (anchors, modes, 16 layers x 2 channels); the global, strike, release and pedal
    sections are read as empty and filled by later items.
*/
class PianoModel
{
public:
    static constexpr int kLayers = 16;
    static constexpr int kChannels = 2;
    static constexpr int kVersion = 2;

    /** The model built from the embedded blob (parsed on first call). */
    static const PianoModel& instance();

    /** Parses `bytes` (for tests and tools); the result is invalid when the data is not a well-formed blob. */
    void load (const std::uint8_t* bytes, std::size_t size);

    bool isValid() const noexcept { return valid; }
    int  numAnchors() const noexcept { return (int) anchors.size(); }

    // --- per anchor (index 0 .. numAnchors() - 1, ascending key)
    int   anchorKey (int a) const noexcept   { return inRange (a) ? anchors[(size_t) a].key : 0; }
    float f1 (int a) const noexcept          { return inRange (a) ? anchors[(size_t) a].f1 : 0.0f; }
    float levelDb (int a) const noexcept     { return inRange (a) ? anchors[(size_t) a].levelDb : 0.0f; }
    int   modeCount (int a) const noexcept   { return inRange (a) ? anchors[(size_t) a].modes : 0; }
    /** Each layer's onset in the anchor's common time frame, seconds. */
    float onset (int a, int layer) const noexcept
    {
        return inRange (a) && layer >= 0 && layer < kLayers ? anchors[(size_t) a].onset[layer] : 0.0f;
    }

    // --- per mode of an anchor (modes are stored longest-lived first)
    int   partial (int a, int m) const noexcept  { return modeOk (a, m) ? (int) bytes[modeBase (a, m)] : 0; }
    int   flags (int a, int m) const noexcept    { return modeOk (a, m) ? (int) bytes[modeBase (a, m) + 1] : 0; }
    /** f / f1 of the mode, and its decay rate in 1/s (amplitude; T60 = 6.91 / decay). */
    float ratio (int a, int m) const noexcept    { return modeOk (a, m) ? readF32 (modeBase (a, m) + 2) : 0.0f; }
    float decay (int a, int m) const noexcept    { return modeOk (a, m) ? readF32 (modeBase (a, m) + 6) : 0.0f; }

    /** Amplitude of a mode at a layer centre and channel (0 = L, 1 = R), recording units; 0 when silent. */
    std::complex<float> amplitude (int a, int m, int layer, int channel) const noexcept;
    /** The same as log-magnitude in dB (-1000 when silent) and phase in radians, straight from the table. */
    bool amplitudeDbPhase (int a, int m, int layer, int channel, double& db, double& phase) const noexcept;

    // --- zones and velocity (plan 2.5)
    /** Nearest anchor to a MIDI key (ties to the lower one); `semitones` = key - anchor key. -1 when invalid. */
    int nearestAnchor (int midiKey, int& semitones) const noexcept;
    /** Frequency and decay-rate factor of a transposition: 2^(semitones / 12) (what resampling does). */
    static float transposeRatio (int semitones) noexcept;

    /** One or two layers to blend for a MIDI velocity: log-magnitude linear, phase by the shortest arc. */
    struct LayerBlend
    {
        int   count = 1;
        int   layer[2] { 0, 0 };
        float weight[2] { 1.0f, 0.0f };   // weight[1] is the interpolation fraction a; weight[0] = 1 - a
        float scale = 1.0f;               // below layer 1: v / v1 (20 log10 rule), else 1
    };
    /** The MIDI velocity at which a layer is reproduced exactly. */
    int layerCentre (int layer) const noexcept { return layer >= 0 && layer < kLayers ? centres[layer] : 0; }
    LayerBlend layerBlend (float velocity) const noexcept;

    /** The amplitude of mode m at a velocity (both channels' blend as above, times blend.scale). */
    std::complex<float> amplitudeAt (int a, int m, const LayerBlend& blend, int channel) const noexcept;
    /** Onset in seconds for a blend (linear between the two layers). */
    float onsetAt (int a, const LayerBlend& blend) const noexcept;

    const char* credit() const noexcept { return creditText.empty() ? "" : creditText.data(); }

private:
    struct Anchor
    {
        int key = 0, modes = 0, strikeModes = 0;
        float f1 = 0, levelDb = 0;
        float onset[kLayers] {};
        std::size_t strgOffset = 0;   // byte offset of the first mode record in `bytes`
    };

    static constexpr std::size_t kModeRecord = 10 + (std::size_t) kLayers * kChannels * 4;   // 138
    static constexpr std::size_t kKeyRecord = 80;

    bool inRange (int a) const noexcept { return valid && a >= 0 && a < (int) anchors.size(); }
    bool modeOk (int a, int m) const noexcept { return inRange (a) && m >= 0 && m < anchors[(size_t) a].modes; }
    std::size_t modeBase (int a, int m) const noexcept { return anchors[(size_t) a].strgOffset + (std::size_t) m * kModeRecord; }
    float readF32 (std::size_t at) const noexcept;
    std::int16_t readI16 (std::size_t at) const noexcept;
    bool parse() noexcept;

    bool valid = false;
    std::vector<std::uint8_t> bytes;     // the whole blob (STRG is decoded on lookup; strike strikes only)
    std::vector<Anchor> anchors;
    int centres[kLayers] {};
    float magStepDb = 0.01f;
    std::vector<char> creditText;   // NUL-terminated (no std::string: the WebAssembly build has no exceptions)
};

} // namespace petrichor
