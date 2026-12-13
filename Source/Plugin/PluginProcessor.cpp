#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "Parameters.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>

#ifndef PETRICHOR_VERSION
 #define PETRICHOR_VERSION "0"
#endif

PetrichorAudioProcessor::PetrichorAudioProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PETRICHOR", petrichor::params::createLayout())
{
    setLatencySamples (0); // no look-ahead; the hammer's 0 to 1 ms jitter is the instrument, not latency
    for (const auto& spec : petrichor::params::all())
        rawParams.push_back (apvts.getRawParameterValue (spec.id));
}

bool PetrichorAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

//==============================================================================
bool UiNoteQueue::noteOn (int key, int velocity)
{
    key = juce::jlimit (0, 127, key);
    velocity = juce::jlimit (1, 127, velocity);
    const juce::ScopedLock sl (writerLock);
    if (fifo.getFreeSpace() <= kNoteOffReserve)
        return false;
    write ({ key, velocity, juce::Time::getMillisecondCounter() });
    held.set ((size_t) key);
    return true;
}

bool UiNoteQueue::noteOff (int key)
{
    key = juce::jlimit (0, 127, key);
    const juce::ScopedLock sl (writerLock);
    if (! held.test ((size_t) key))
        return false;
    // Cannot be full: every accepted note-on left kNoteOffReserve (>= 128) slots, and at most 128 keys are held.
    jassert (fifo.getFreeSpace() > 0);
    if (fifo.getFreeSpace() <= 0)
        return false;
    write ({ key, 0, juce::Time::getMillisecondCounter() });
    held.reset ((size_t) key);
    return true;
}

bool UiNoteQueue::isKeyDown (int key) const
{
    const juce::ScopedLock sl (writerLock);
    return juce::isPositiveAndBelow (key, 128) && held.test ((size_t) key);
}

void UiNoteQueue::write (const Note& note) noexcept
{
    int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
    fifo.prepareToWrite (1, start1, size1, start2, size2);
    if (size1 > 0)
        notes[(size_t) start1] = note;
    else if (size2 > 0)
        notes[(size_t) start2] = note;
    fifo.finishedWrite (size1 + size2);
}

//==============================================================================
void PetrichorAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    engine.prepare (sampleRate, samplesPerBlock);
    resetPending.store (false); // a freshly prepared engine needs no reset
    uiNotes.discardPending();   // (never concurrent with processBlock: prepareToPlay may read the queue)
}

void PetrichorAudioProcessor::reset()
{
    resetPending.store (true); // done on the audio thread, at the start of the next processBlock
}

double PetrichorAudioProcessor::tailSeconds (double sustain, double rumbleDecaySeconds) noexcept
{
    // Measured by PetrichorPluginTests ("tail"): A0 at V127, pedal down, weather off, takes 59.5 s (Sustain 0.3 to 0.5),
    // 65 s (1), 115 s (2) and 170 s (3) after its note-off to fall below -90 dBFS, the longest ring of any key. The
    // bound is a floor and a slope in Sustain; the rumble's swell time scale (Rumble Decay) comes on top.
    constexpr double kFloorSeconds = 66.0, kSecondsPerSustain = 58.0;
    return std::max (kFloorSeconds, kSecondsPerSustain * sustain) + rumbleDecaySeconds;
}

double PetrichorAudioProcessor::getTailLengthSeconds() const
{
    return tailSeconds ((double) apvts.getRawParameterValue ("sustain")->load(),
                        (double) apvts.getRawParameterValue ("rumble_decay")->load());
}

void PetrichorAudioProcessor::handleMidi (const juce::MidiMessage& m) noexcept
{
    if (m.isNoteOn())
        engine.noteOn (m.getNoteNumber(), m.getVelocity());
    else if (m.isNoteOff())
        engine.noteOff (m.getNoteNumber());
    else if (m.isSustainPedalOn())
        engine.setSustainPedal (true);
    else if (m.isSustainPedalOff())
        engine.setSustainPedal (false);
    else if (m.isSoftPedalOn())
        engine.setSoftPedal (true);
    else if (m.isSoftPedalOff())
        engine.setSoftPedal (false);
    else if (m.isAllSoundOff())
        engine.fadeSoundOff(); // CC120: a 3 ms fade of the piano, then silence (the weather is not a note)
    else if (m.isAllNotesOff())
        engine.allNotesOff();
    else if (m.isResetAllControllers())
    {
        engine.setSustainPedal (false); // releases pedal-held strings; keys still down keep sounding
        engine.setSoftPedal (false);
    }
}

void PetrichorAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const int numSamples = buffer.getNumSamples();

    if (resetPending.exchange (false))
        engine.reset();

    petrichor::EngineParams p;
    const auto& specs = petrichor::params::all();
    for (size_t i = 0; i < specs.size(); ++i)
        p.*(specs[i].field) = rawParams[i]->load (std::memory_order_relaxed);
    engine.setParams (p);

    const int numChannels = buffer.getNumChannels();
    float* left = numChannels > 0 ? buffer.getWritePointer (0) : nullptr;
    float* right = numChannels > 1 ? buffer.getWritePointer (1) : nullptr;

    // Mono hosts: the right channel is rendered into a small scratch buffer and folded down. A block with no channels
    // still advances the engine and handles its MIDI (into scratch, discarded), so no note-off is lost.
    float scratchLeft[256], scratchRight[256];

    int position = 0;
    auto renderUpTo = [&] (int end)
    {
        while (position < end)
        {
            if (right != nullptr)
            {
                engine.process (left + position, right + position, end - position);
                position = end;
            }
            else
            {
                const int n = std::min (end - position, (int) std::size (scratchRight));
                engine.process (left != nullptr ? left + position : scratchLeft, scratchRight, n);
                if (left != nullptr)
                    for (int i = 0; i < n; ++i)
                        left[position + i] = 0.5f * (left[position + i] + scratchRight[i]);
                position += n;
            }
        }
    };

    // The on-screen keyboard's notes enter at sample 0, after the host's events at sample 0, as channel-1 notes
    // through the same handler. They come from a lock-free queue: the host's MidiBuffer is never written.
    bool uiNotesRead = false;
    auto readUiNotes = [this, &uiNotesRead]
    {
        uiNotesRead = true;
        uiNotes.read ([this] (int key, int velocity)
        {
            handleMidi (velocity > 0 ? juce::MidiMessage::noteOn (1, key, (juce::uint8) velocity)
                                     : juce::MidiMessage::noteOff (1, key));
        });
    };

    // Split the block at each MIDI timestamp so events are sample accurate.
    for (const auto metadata : midi)
    {
        const int at = juce::jlimit (position, numSamples, metadata.samplePosition);
        if (! uiNotesRead && at > 0)
            readUiNotes();
        renderUpTo (at);
        handleMidi (metadata.getMessage());
    }
    if (! uiNotesRead)
        readUiNotes();
    renderUpTo (numSamples);

    for (int ch = 2; ch < numChannels; ++ch)
        buffer.clear (ch, 0, numSamples);

    publishTelemetry();
}

void PetrichorAudioProcessor::publishTelemetry() noexcept
{
    const auto& t = engine.getTelemetry();
    constexpr auto relaxed = std::memory_order_relaxed;
    telemetry.windSpeed.store (t.windSpeed, relaxed);
    telemetry.windGust.store (t.windGust, relaxed);
    telemetry.gustFactor.store (t.gustFactor, relaxed);
    telemetry.rainRate.store (t.rainRate, relaxed);
    telemetry.lambda.store (t.lambda, relaxed);
    telemetry.grainRate.store (t.grainRate, relaxed);
    telemetry.meanDropMM.store (t.meanDropMM, relaxed);
    telemetry.impactSpeed.store (t.impactSpeed, relaxed);
    telemetry.activeVoices.store (t.activeVoices, relaxed);
    telemetry.lastStrikeDistance.store (t.lastStrikeDistance, relaxed);
    telemetry.lastStrikeKey.store (t.lastStrikeKey, relaxed);
    telemetry.lastStrikeVelocity.store (t.lastStrikeVelocity, relaxed);
    for (size_t i = 0; i < t.keyLevels.size(); ++i)
        telemetry.keyLevels[i].store (t.keyLevels[i], relaxed);
    telemetry.strikeCount.store (t.strikeCount, std::memory_order_release);
}

juce::AudioProcessorEditor* PetrichorAudioProcessor::createEditor()
{
    return new PetrichorAudioProcessorEditor (*this);
}

void PetrichorAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty ("stateVersion", kStateVersion, nullptr);
    state.setProperty ("pluginVersion", juce::String (PETRICHOR_VERSION), nullptr);
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

namespace
{
    /** A number from state text: digits, sign, point and exponent only, and finite. Anything else is not a number. */
    std::optional<double> parseNumber (const juce::String& text)
    {
        const auto t = text.trim();
        if (t.isEmpty() || ! t.containsOnly ("0123456789+-.eE") || ! t.containsAnyOf ("0123456789"))
            return std::nullopt;
        const double v = t.getDoubleValue();
        if (! std::isfinite (v))
            return std::nullopt;
        return v;
    }
}

void PetrichorAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    // Parse everything first; data that is empty, truncated, random or not ours changes nothing.
    if (data == nullptr || sizeInBytes <= 0)
        return;
    // A binary state is a magic number, the text's length and the text; one whose text is cut short is not ours.
    juce::uint32 magic = 0, length = 0;
    if (sizeInBytes <= 8)
        return;
    std::memcpy (&magic, data, 4);
    std::memcpy (&length, static_cast<const char*> (data) + 4, 4);
    if (juce::ByteOrder::swapIfBigEndian (magic) != 0x21324356u
        || juce::ByteOrder::swapIfBigEndian (length) == 0
        || juce::ByteOrder::swapIfBigEndian (length) > (juce::uint32) (sizeInBytes - 8))
        return;
    const auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType()))
        return;

    // No stateVersion: v0, the bare APVTS tree (same ids); a stateVersion that is not a positive number counts as
    // v0 too. A newer version loads the ids this build knows and ignores the rest. Every id of this build is then set
    // explicitly: a missing one, or one whose value is not a number (NaN, inf, text), goes to its starting value (its
    // default, or for a parameter added after the state's version the value that reproduces how that state sounded,
    // params::kLegacyValues: v0 and v1 load storm_follow 0); a number out of range is clamped.
    const auto& specs = petrichor::params::all();
    const int version = juce::jmax (0, xml->getIntAttribute ("stateVersion", 0));
    std::vector<float> values (specs.size());
    for (size_t i = 0; i < specs.size(); ++i)
    {
        values[i] = specs[i].defaultValue;
        for (const auto& legacy : petrichor::params::kLegacyValues)
            if (version < legacy.sinceVersion && std::strcmp (legacy.id, specs[i].id) == 0)
                values[i] = legacy.before;
    }

    for (const auto* child : xml->getChildIterator())
    {
        if (! child->hasTagName ("PARAM") || ! child->hasAttribute ("id") || ! child->hasAttribute ("value"))
            continue;
        const auto id = child->getStringAttribute ("id");
        for (size_t i = 0; i < specs.size(); ++i)
            if (id == specs[i].id)
                if (const auto v = parseNumber (child->getStringAttribute ("value")))
                    values[i] = (float) juce::jlimit ((double) specs[i].min, (double) specs[i].max, *v);
    }

    for (size_t i = 0; i < specs.size(); ++i)
        if (auto* parameter = apvts.getParameter (specs[i].id))
            parameter->setValueNotifyingHost (parameter->convertTo0to1 (values[i]));
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PetrichorAudioProcessor();
}
