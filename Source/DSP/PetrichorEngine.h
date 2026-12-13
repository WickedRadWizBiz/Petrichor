#pragma once

#include <array>
#include <vector>
#include "PianoBody.h"
#include "PianoVoice.h"
#include "RainTexture.h"
#include "StormWind.h"
#include "SympatheticResonance.h"
#include "WindAir.h"

namespace petrichor
{

/** Every user-facing control, in physical units. Mirrors the plug-in's parameter layout. */
struct EngineParams
{
    // Piano
    float hammerHardness = 0.5f;   // 0..1
    float sustain        = 1.0f;   // string decay multiplier, 0.3..3
    float unisonCents    = 1.2f;   // 0..4
    float stereoWidth    = 0.7f;   // 0..1
    float pianoLevelDb   = 0.0f;

    // Thunder = the hammer-string interaction (velocity = distance). Always fused.
    float stormDistanceM = 600.0f;  // distance of a velocity-1 strike
    float crackLevel     = 0.3f;    // 0..1, broadband crack in the hammer force
    float airAbsorption  = 0.35f;   // 0..1, scales alpha(f) applied to the strike
    float rumbleMix      = 0.5f;    // 0..1, rumble modulation depth below C4: pitch sag and darkening, level held (0 = off)
    float rumbleDecayS   = 3.5f;    // rumble swell train time scale T (s), x (0.5 + 0.5 d)

    // Wind (Kolmogorov / Strouhal)
    float windSpeedMs    = 8.0f;    // 0..30
    float turbulence     = 0.35f;   // 0..1
    float gustLengthM    = 12.0f;   // integral length scale
    float windBlend      = 0.7f;    // 0 = overlay (audible wind layer), 1 = fused into the notes
    float windPitch      = 0.35f;   // fused: how far notes bend with the wind, 0..1
    float windTimbre     = 0.4f;    // fused: gust brightness + band-pass sweep, 0..1
    float windAir        = 0.3f;    // overlay: level of the audible wind layer, 0..1

    // Rain (Marshall-Palmer granular)
    float rainRateMMh    = 8.0f;    // 0..150
    float rainCoupling   = 0.6f;    // 0..1
    float rainLevel      = 0.35f;   // 0..1
    float rainSurface    = 0.3f;    // 0..1
    float rainBlend      = 0.5f;    // 0 = overlay layer, 1 = fused into the piano sound
    float rainFollow     = 0.6f;    // overlay: how much the rain follows the piano's dynamics

    // Storm
    float stormFollow    = 0.5f;    // 0..1, how much the wind and rain follow the playing (note-on velocity and rate)

    // Global
    float tuningA4Hz     = 440.0f;
    float character      = 0.0f;    // I (acoustic grand) .. II (Rhodes-style tine piano)
    float resonance      = 0.5f;    // sympathetic string resonance (I side), 0..1
    float masterDb       = -2.0f;
};

/** Live state for the visualiser. */
struct EngineTelemetry
{
    float windSpeed = 0.0f, windGust = 0.0f, gustFactor = 1.0f;
    float rainRate = 0.0f, lambda = 0.0f, grainRate = 0.0f, meanDropMM = 0.0f, impactSpeed = 0.0f;
    int   activeVoices = 0;
    uint32_t strikeCount = 0;
    float lastStrikeDistance = 0.0f, lastStrikeKey = 0.0f, lastStrikeVelocity = 0.0f;
    std::array<float, 88> keyLevels {};
};

/**
    Petrichor Piano: a modal piano whose strikes are lightning, whose sustain breathes with
    Kolmogorov wind and which sits in a wind-coupled Marshall-Palmer rain.

    Real-time safe after prepare(): no allocation, no locks. Events are applied at block
    boundaries, so split blocks at MIDI timestamps for sample accuracy.

    Block-size invariant: everything that is not per sample happens once per control tick
    (kControlBlock samples, counted from prepare()), whatever the host's block sizes and split points.
    Parameters that act continuously glide per tick (SmoothedParams, tau kSmoothSeconds) and the gains
    ramp per sample inside the tick, so a host's parameter jump does not click.
*/
class PetrichorEngine
{
public:
    static constexpr int kMaxVoices    = 64;
    static constexpr int kControlBlock = 32;
    /** Time constant (s) of the per-tick glide of the continuous parameters (SmoothedParams). */
    static constexpr float kSmoothSeconds = 0.02f;
    /** Length (s) of the output fade of fadeSoundOff() (CC120). */
    static constexpr float kSoundOffFadeSeconds = 0.003f;
    /** H1c: the releases (key or pedal up, CC123) per control tick that set up Piano I's release at once, exactly; the
        others stream their tables' pool modes and hand their dampers to the body's late dampers (PianoBody::dampLater,
        at most PianoBody::kDamperDelaySeconds later). */
    static constexpr int kExactReleasesPerTick = 2;
    /** H1c: the set-up work (units of about 1 us on the reference machine: PianoBody's kWork* and kWorkVoiceStrike)
        any one control tick may take in the host tests' worst scenes (64 releases at once, 16 steals at once, CC123):
        twice a plain 32-sample tick of 64 voices there (about 400 us), so that the busiest block stays within 3 x the
        median. */
    static constexpr int kSetupBudget = 800;
    static constexpr int kWorkVoiceStrike = 75;   // a stolen voice's stand-in: the copy and PianoVoice::strike()
    /** The largest set-up work of a control tick (with the events before it) since resetSetupPeak(). */
    int getSetupPeak() const noexcept { return setupPeak; }
    void resetSetupPeak() noexcept { setupPeak = 0; }
    /** The playing activity A (0..1) that raises the wind and the rain (storm_follow; atmos::stormFollowWind/Rain):
        from the note-ons alone, updated once per control tick; 0 after prepare(), kept by reset() and CC120. */
    float getPlayingActivity() const noexcept { return activity; }

    void prepare (double sampleRate, int maxBlockSize);
    void reset();

    /** Sets the target. The continuous parameters glide to it per control tick (SmoothedParams); until the first
        sample after prepare() they follow it exactly. */
    void setParams (const EngineParams& p) noexcept
    {
        params = p;
        if (! primed)
            live = smoothedFrom (p);
    }
    const EngineParams& getParams() const noexcept  { return params; }

    void noteOn (int midiKey, int midiVelocity) noexcept;
    void noteOff (int midiKey) noexcept;
    void setSustainPedal (bool down) noexcept;
    void setSoftPedal (bool down) noexcept { softPedal = down; }
    void allNotesOff() noexcept;
    /** Silences every voice, the body and the combs at once and releases both pedals (reset(); tests). */
    void allSoundOff() noexcept;
    /** MIDI CC120: the piano's output fades to zero over kSoundOffFadeSeconds (a raised cosine, per sample), then
        allSoundOff(). The weather is not a note and keeps sounding. A note-on during the fade ends it at once. */
    void fadeSoundOff() noexcept;
    /** Notes waiting for a stolen voice's 4 ms fade (they start on the first control tick after it). */
    int getPendingNotes() const noexcept;

    /** Renders numSamples into left/right (overwrites). */
    void process (float* left, float* right, int numSamples) noexcept;

    const EngineTelemetry& getTelemetry() const noexcept { return telemetry; }
    double getSampleRate() const noexcept { return sampleRate; }

    /** Which of Piano I's shared classes play: the body bank (G) and the strike modes (K). Both by default;
        tests and tools (PetrichorRender's PETRICHOR_BODY / PETRICHOR_STRIKE) switch them off to isolate the strings. */
    void setModelClasses (bool playBody, bool playStrike) noexcept { body.setClasses (playBody, playStrike); }
    /** Whether Piano I's release noise and sustain-pedal sound play (both by default; PetrichorRender's
        PETRICHOR_RELEASE / PETRICHOR_PEDAL switch them off, e.g. to isolate the damper). */
    void setModelNoises (bool release, bool pedal) noexcept { body.setNoises (release, pedal); }
    /** Whether Piano I's release string resonance (HARM) plays and the dampers take their voices' shares of the
        body bank (both by default; PetrichorRender's PETRICHOR_HARM / PETRICHOR_DAMPBANK). */
    void setReleaseResonance (bool harm, bool dampBank) noexcept { body.setReleaseResonance (harm, dampBank); }
    const PianoBody& getBody() const noexcept { return body; }

private:
    struct VoiceSlot
    {
        PianoVoice* voice = nullptr;   // (in voiceStore)
        bool keyHeld = false;
        bool hasPending = false;
        int pendingKey = 0;
        float pendingVelocity = 0.0f;
        uint64_t startOrder = 0;
        // H1c: the pending note struck ahead on a stand-in (strikeEarly()), its body strike's handle, and what it was
        // struck with (a change before it starts strikes it again, as usual).
        PianoVoice* early = nullptr;
        int earlyBody = -1;
        int earlyKey = -1;
        float earlyVelocity = 0.0f;
        StrikeSettings earlySettings;
        bool earlyFailed = false;      // H1e: the body had no room after all: struck when it starts, never again ahead
        // H1e: the pending note's body-strike shape (PianoVoice::bodyStrikeShape(): its crossfade costs as much as a
        // contact), worked out once per pending note and again only when the crack or the character moves.
        PianoVoice::BodyStrikeShape shape;
        float shapeMultipath = 0.0f, shapeCharacter = 0.0f;
        bool shapeKnown = false;
    };

    /** Piano I's release noise per key, armed at each strike with its level at the strike (the SFZ plays a key's
        rel region at every release, whether or not the note still sounds): the release plays it from the voice
        while the voice is active, else from here, with rt_decay for the time since the strike. */
    struct KeyRelease
    {
        BodyRelease release;
        uint64_t strikeClock = 0;
        bool armed = false, held = false;
    };

    /** The parameters that act continuously (not at a strike or an event): each glides toward the target set by
        setParams() once per control tick, tau kSmoothSeconds. Until the first sample after prepare() they follow
        the target exactly (nothing has sounded yet), so a constant setting renders as if it had never moved. */
    struct SmoothedParams
    {
        float stereoWidth = 0.7f, tuningA4Hz = 440.0f, resonance = 0.5f, character = 0.0f;
        float rainLevel = 0.35f, rainBlend = 0.5f, windBlend = 0.7f, windTimbre = 0.4f, turbulence = 0.35f, pianoLevelDb = 0.0f, masterDb = -2.0f;
        float stormFollow = 0.5f;
    };
    static SmoothedParams smoothedFrom (const EngineParams& p) noexcept;
    void advanceSmoothing (float dt) noexcept;

    void controlTick (float dt) noexcept;
    /** The storm follows the playing: the note-on deposits since the last tick feed the leaky note-rate counter and
        the activity glides toward its target (atmos::playingActivityTarget). Once per control tick. */
    void updateActivity (float dt) noexcept;
    void landDrops() noexcept;
    /** The key is up and the pedal too: the damper lands (once per strike) and Piano I's release noise plays. */
    void releaseVoice (VoiceSlot& slot) noexcept;
    /** A released key's noise when no voice played it (its voice fell silent or was stolen): once per strike. */
    void playKeyRelease (int key) noexcept;
    void renderBlock (float* left, float* right, int numSamples) noexcept;
    StrikeSettings makeStrikeSettings() const noexcept;
    int findVoiceForKey (int key) const noexcept;
    int findFreeOrStealVoice() noexcept;

    double sampleRate = 48000.0;
    EngineParams params;          // the target: strike- and event-time reads use it directly
    SmoothedParams live;          // the continuous parameters, glided per control tick
    bool primed = false;          // a control tick has run since prepare()

    std::vector<VoiceSlot> voices = std::vector<VoiceSlot> (kMaxVoices);
    // The voices (heap: each carries its contact buffers): the slots' and, H1c, the stand-ins for stolen voices'
    // next notes (a stand-in and the voice it replaces swap places when the note starts).
    static constexpr int kSpareVoices = PianoBody::kMaxPrepared;
    // strikeEarly()'s schedule: at least kEarlyMinWork units a tick (PianoBody's kWork*, kWorkVoiceStrike), over at
    // most kEarlyMaxTicks ticks (a 4 ms fade is 24 ticks at 192 kHz).
    static constexpr int kEarlyMinWork = 100, kEarlyMaxTicks = 32;
    std::vector<PianoVoice> voiceStore = std::vector<PianoVoice> (kMaxVoices + kSpareVoices);
    std::array<PianoVoice*, kSpareVoices> spares {};
    int spareCount = 0;
    void strikeEarly (const StrikeSettings& s) noexcept;
    static const PianoVoice::BodyStrikeShape& pendingShape (VoiceSlot& slot, const StrikeSettings& s) noexcept;
    void commitEarly (VoiceSlot& slot) noexcept;
    void dropEarly (VoiceSlot& slot) noexcept;
    static bool sameSettings (const StrikeSettings& a, const StrikeSettings& b) noexcept;
    StormWind wind;
    RainTexture rain;
    WindAir air;

    // Piano I's body bank and strike modes, shared by every voice (fed at each strike).
    PianoBody body;
    void strikeVoice (PianoVoice& v, int key, float velocity01, const StrikeSettings& s) noexcept;
    /** The voice's slot index (its owner id in the body), -1 when it is not one of the engine's voices. */
    int ownerOf (const PianoVoice& v) const noexcept;
    Rng pedalRng;   // which of the pedal recordings' variants plays (seeded: renders are deterministic)
    std::array<KeyRelease, 128> keyRelease {};
    uint64_t clock = 0;   // samples rendered since prepare()

    SympatheticResonance sympathetic;
    std::vector<float> voiceLeft, voiceRight, bodyLeft, bodyRight, pianoMono, pianoLeft, pianoRight;

    // What the rain hears of the piano, measured on the dry piano bus.
    PianoFollow pianoFollow;
    double followEnergy = 0.0, followSlopeEnergy = 0.0;
    int followSamples = 0;
    float followPrevious = 0.0f;
    // The storm follows the playing: the note-on weights since the last tick (/ s), the velocity-weighted note rate
    // (weighted notes/s) and the activity A (0..1). Open-loop (note-ons only); zeroed by prepare() alone.
    float activityPending = 0.0f, noteRate = 0.0f, activity = 0.0f;
    Rng dropRng { 0xD20Bu };
    int numDropEvents = 0;

    int samplesUntilControl = 0;
    int fadeLength = 0, fadeLeft = 0;   // fadeSoundOff(): samples in the fade and still to render (0 = none)
    bool sustainPedal = false, softPedal = false;
    uint64_t noteCounter = 0;
    // Piano and master gains: a one-pole advanced once per control tick (gainCoeff, the same time constant at every
    // rate), ramped linearly across the tick's samples; the running value carries across a tick split into chunks.
    float gainCoeff = 0.05f;
    float voiceGainSmoothed = 1.0f, masterGainSmoothed = 0.7f;     // at the end of the current tick
    float voiceGainRun = 1.0f, masterGainRun = 0.7f;               // at the next sample
    float voiceGainStep = 0.0f, masterGainStep = 0.0f;             // per sample in the current tick
    std::vector<float> voiceGains, masterGains;                    // per-sample gains of the current chunk

    EngineTelemetry telemetry;

    // H1c: the releases since the last control tick, and the set-up work of this tick (events included) and the peak.
    int releasesThisTick = 0, setupSpent = 0, setupPeak = 0;
};

} // namespace petrichor
