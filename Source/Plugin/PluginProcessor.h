#pragma once

#include <JuceHeader.h>
#include <array>
#include <bitset>
#include "PetrichorEngine.h"

/** Notes of the editor's on-screen keyboard on their way to the audio thread. The audio thread is the only reader: it
    takes them from a juce::AbstractFifo over a fixed array, with no lock and no allocation. Writers (the editor's
    native functions, on the message thread) are serialised by a lock the audio thread never takes.

    A note-off is never refused: a note-on is accepted only while more than kNoteOffReserve slots are free, and a
    note-off is queued only for a key the queue holds (held when its note-on was accepted, released by its note-off).
    At most 128 note-offs are ever owed, so the reserve always has room for them. */
class UiNoteQueue
{
public:
    static constexpr int kCapacity = 1024;      // AbstractFifo holds kCapacity - 1
    static constexpr int kNoteOffReserve = 128; // slots only a note-off may use
    /** A note-on that waited longer than this (the host was not calling processBlock) is dropped when it is read, as
        MidiKeyboardState dropped events older than 500 ms. Note-offs are always delivered. */
    static constexpr juce::uint32 kStaleMilliseconds = 500;

    /** Writer side (any thread but the audio thread). Keys are clamped to 0-127, velocities to 1-127. Returns false if
        the note-on found the queue full up to the reserve (the key is then not held). */
    bool noteOn (int key, int velocity);
    /** Writer side. Returns false if the key is not held (there is nothing of this keyboard's to release). */
    bool noteOff (int key);
    /** Writer side: the key is held (its note-on was queued, its note-off not yet). */
    bool isKeyDown (int key) const;

    /** Reader side (the audio thread, or prepareToPlay while no block runs): calls fn (key, velocity) for each queued
        note in order (velocity 0: note-off), skipping stale note-ons. A key whose note-on was skipped (or discarded)
        has its next note-off skipped too, unless an earlier note-on of the keyboard on that key did reach the engine
        and is still unreleased (two pointers on one key): the keyboard's note never reached the engine, so its
        note-off must not release a host note on the same key; but a note it did play must still be released. No
        lock, no allocation. */
    template <typename Function>
    void read (Function&& fn) noexcept
    {
        const int ready = fifo.getNumReady();
        if (ready <= 0)
            return;
        const auto now = juce::Time::getMillisecondCounter();
        int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
        fifo.prepareToRead (ready, start1, size1, start2, size2);
        auto deliver = [&] (int start, int size)
        {
            for (int i = start; i < start + size; ++i)
            {
                const auto& n = notes[(size_t) i];
                const auto k = (size_t) n.key;
                if (n.velocity == 0)
                {
                    if (! dropped.test (k))
                        fn (n.key, 0);
                    dropped.reset (k);
                    delivered.reset (k);
                }
                else if (now - n.timeMs <= kStaleMilliseconds)
                {
                    dropped.reset (k);
                    delivered.set (k);
                    fn (n.key, n.velocity);
                }
                else if (! delivered.test (k))
                {
                    dropped.set (k);
                }
            }
        };
        deliver (start1, size1);
        deliver (start2, size2);
        fifo.finishedRead (size1 + size2);
    }

    /** Reader side: drops everything queued (prepareToPlay; the engine is cleared there anyway). A note-on dropped here
        has its later note-off skipped, as a stale one's; so has a note that already reached the engine (prepareToPlay
        clears the engine, so its note-off must not release a later host note on the key). */
    void discardPending() noexcept
    {
        dropped |= delivered;
        delivered.reset();
        const int ready = fifo.getNumReady();
        if (ready <= 0)
            return;
        int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
        fifo.prepareToRead (ready, start1, size1, start2, size2);
        auto drop = [this] (int start, int size)
        {
            for (int i = start; i < start + size; ++i)
            {
                const auto& n = notes[(size_t) i];
                if (n.velocity == 0)
                    dropped.reset ((size_t) n.key);
                else
                    dropped.set ((size_t) n.key);
            }
        };
        drop (start1, size1);
        drop (start2, size2);
        fifo.finishedRead (size1 + size2);
    }

private:
    struct Note
    {
        int key = 0, velocity = 0;  // velocity 0: note-off
        juce::uint32 timeMs = 0;    // juce::Time::getMillisecondCounter() when queued
    };

    void write (const Note& note) noexcept;

    juce::AbstractFifo fifo { kCapacity };
    std::array<Note, (size_t) kCapacity> notes {};
    std::bitset<128> held;             // writer side, under writerLock
    std::bitset<128> dropped;          // reader side only: the key's last note-on was dropped (its note-off is skipped)
    std::bitset<128> delivered;        // reader side only: a note-on of the key reached the engine, not yet released
    juce::CriticalSection writerLock;  // never taken by the audio thread
};

/** Lock-free snapshot of the engine's telemetry for the editor (written on the audio thread). */
struct TelemetrySnapshot
{
    std::atomic<float> windSpeed { 0.0f }, windGust { 0.0f }, gustFactor { 1.0f };
    std::atomic<float> rainRate { 0.0f }, lambda { 0.0f }, grainRate { 0.0f }, meanDropMM { 0.0f }, impactSpeed { 0.0f };
    std::atomic<int> activeVoices { 0 };
    std::atomic<uint32_t> strikeCount { 0 };
    std::atomic<float> lastStrikeDistance { 0.0f }, lastStrikeKey { 0.0f }, lastStrikeVelocity { 0.0f };
    std::array<std::atomic<float>, 88> keyLevels {};
};

class PetrichorAudioProcessor : public juce::AudioProcessor
{
public:
    PetrichorAudioProcessor();
    ~PetrichorAudioProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    /** A host's transport stop / flush. Hosts may call it from a thread other than the audio thread (the AU wrapper takes
        no lock), so it only raises a flag; the next processBlock clears every voice, the body and the combs at once
        (the weather goes on) before it handles MIDI. */
    void reset() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override;

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    /** Version of the saved state. 1: root PETRICHOR with stateVersion and pluginVersion attributes. A state with no
        stateVersion is v0 (the bare APVTS tree of builds before versioning; same parameter ids). 2: adds
        `storm_follow`; states before 2 load it as 0 (the storm did not follow the playing then;
        params::kLegacyValues). */
    static constexpr int kStateVersion = 2;

    /** The tail: how long the piano rings after its last note at the current Sustain, in seconds. */
    static double tailSeconds (double sustain, double rumbleDecaySeconds) noexcept;

    juce::AudioProcessorValueTreeState apvts;

    /** The editor's on-screen keyboard (the UI's noteOn / noteOff native functions): channel-1 notes for the next
        processBlock, at its sample 0 after the host's events there. Message thread (never the audio thread); see
        UiNoteQueue. queueUiNoteOn returns false if the queue was full; queueUiNoteOff returns false for a key the
        keyboard does not hold. */
    bool queueUiNoteOn (int key, int velocity)  { return uiNotes.noteOn (key, velocity); }
    bool queueUiNoteOff (int key)               { return uiNotes.noteOff (key); }
    bool isUiKeyDown (int key) const            { return uiNotes.isKeyDown (key); }

    const TelemetrySnapshot& getTelemetry() const noexcept { return telemetry; }

private:
    void handleMidi (const juce::MidiMessage& m) noexcept;
    void publishTelemetry() noexcept;

    petrichor::PetrichorEngine engine;
    std::vector<std::atomic<float>*> rawParams;
    std::atomic<bool> resetPending { false };
    UiNoteQueue uiNotes;
    TelemetrySnapshot telemetry;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PetrichorAudioProcessor)
};
