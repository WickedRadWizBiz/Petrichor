#include "PetrichorEngine.h"

namespace petrichor
{

namespace
{
    /** Equal-power Overlay <-> Fuse blend. */
    inline float overlayAmount (float blend) noexcept { return std::cos (clampf (blend, 0.0f, 1.0f) * kPi * 0.5f); }
    inline float fuseAmount (float blend) noexcept    { return std::sin (clampf (blend, 0.0f, 1.0f) * kPi * 0.5f); }

    /** Piano bus RMS that counts as "moderately loud" for the rain's follow envelope. */
    constexpr float kFollowReference = 0.04f;
}

void PetrichorEngine::prepare (double newSampleRate, int /*maxBlockSize*/)
{
    sampleRate = newSampleRate;

    uint32_t seed = 0x5EED1234u;
    for (int i = 0; i < kMaxVoices; ++i)
    {
        auto& slot = voices[(size_t) i];
        slot.voice = &voiceStore[(size_t) i];
        slot.voice->prepare (sampleRate, seed += 0x9E3779B9u);
        slot.keyHeld = slot.hasPending = slot.earlyFailed = false;
        slot.early = nullptr;
        slot.earlyBody = -1;
    }
    // H1c: the stand-ins for stolen voices' next notes (their seeds do not matter: a stand-in copies its voice).
    spareCount = 0;
    for (int i = 0; i < kSpareVoices; ++i)
    {
        auto& v = voiceStore[(size_t) (kMaxVoices + i)];
        v.prepare (sampleRate, 0x57A2Du + (uint32_t) i);
        spares[(size_t) spareCount++] = &v;
    }
    keyRelease.fill (KeyRelease{});
    clock = 0;

    wind.reset (0xC0FFEEu);
    rain.prepare (sampleRate, 0xDA1Bu);
    air.prepare (sampleRate, 0xA1Bu);

    live = smoothedFrom (params);
    primed = false;

    body.prepare (sampleRate);
    body.setStereoWidth (live.stereoWidth);
    pedalRng.setSeed (0x9EDA1u);

    sympathetic.prepare (sampleRate);
    for (auto* b : { &voiceLeft, &voiceRight, &bodyLeft, &bodyRight, &pianoMono, &pianoLeft, &pianoRight, &voiceGains, &masterGains })
        b->assign (kControlBlock, 0.0f);

    pianoFollow = PianoFollow{};
    followEnergy = followSlopeEnergy = 0.0;
    followSamples = 0;
    followPrevious = 0.0f;
    activityPending = noteRate = activity = 0.0f;

    samplesUntilControl = 0;
    // The power-on state: no pedal, no fade, no queued drops, the strike and drop counters at their seeds.
    sustainPedal = softPedal = false;
    fadeLength = fadeLeft = 0;
    noteCounter = 0;
    dropRng.setSeed (0xD20Bu);
    numDropEvents = 0;
    // 0.05 per tick at 48 kHz (tau ~13 ms), the same time at every rate.
    gainCoeff = 0.05f * (float) (48000.0 / sampleRate);
    voiceGainSmoothed = voiceGainRun = dbToGain (params.pianoLevelDb);
    masterGainSmoothed = masterGainRun = dbToGain (params.masterDb);
    voiceGainStep = masterGainStep = 0.0f;
    telemetry = EngineTelemetry{};
    releasesThisTick = setupSpent = setupPeak = 0;
}

void PetrichorEngine::reset()
{
    allSoundOff();
}

//==============================================================================
StrikeSettings PetrichorEngine::makeStrikeSettings() const noexcept
{
    StrikeSettings s;
    s.a4Hz           = params.tuningA4Hz;
    s.hammerHardness = params.hammerHardness;
    s.decayScale     = params.sustain;
    s.unisonCents    = params.unisonCents;
    s.maxDistanceM   = params.stormDistanceM;
    s.absorption     = params.airAbsorption;
    s.crackLevel     = params.crackLevel;
    s.multipath      = 0.67f * params.crackLevel; // the hammer's soft re-contacts belong to the strike
    s.rumbleLevel    = params.rumbleMix;          // rumble modulation below C4 (pitch sag, darkening): its depth
    s.rumbleSeconds  = params.rumbleDecayS;       // its swell train's time scale T (s)
    s.character      = params.character;
    s.stereoWidth    = live.stereoWidth;            // glided: the voices follow it per tick
    s.softPedal      = softPedal;
    return s;
}

PetrichorEngine::SmoothedParams PetrichorEngine::smoothedFrom (const EngineParams& p) noexcept
{
    SmoothedParams s;
    s.stereoWidth  = p.stereoWidth;
    s.tuningA4Hz   = p.tuningA4Hz;
    s.resonance    = p.resonance;
    s.character    = p.character;
    s.rainLevel    = p.rainLevel;
    s.rainBlend    = p.rainBlend;
    s.windBlend    = p.windBlend;
    s.windTimbre   = p.windTimbre;
    s.turbulence   = p.turbulence;
    s.pianoLevelDb = p.pianoLevelDb;
    s.masterDb     = p.masterDb;
    s.stormFollow  = p.stormFollow;
    return s;
}

void PetrichorEngine::advanceSmoothing (float dt) noexcept
{
    const SmoothedParams target = smoothedFrom (params);
    if (! primed)
    {
        live = target;   // nothing has sounded since prepare(): start at the settings
        primed = true;
    }
    else
    {
        // One-pole per tick; within `snap` of the target (far below audibility) it lands exactly on it.
        const float a = 1.0f - std::exp (-dt / kSmoothSeconds);
        auto glide = [a] (float& v, float to, float snap) noexcept
        {
            const float d = to - v;
            v = std::abs (d) <= snap ? to : v + d * a;
        };
        glide (live.stereoWidth,  target.stereoWidth,  1.0e-6f);
        glide (live.tuningA4Hz,   target.tuningA4Hz,   1.0e-4f);
        glide (live.resonance,    target.resonance,    1.0e-6f);
        glide (live.character,    target.character,    1.0e-6f);
        glide (live.rainLevel,    target.rainLevel,    1.0e-6f);
        glide (live.rainBlend,    target.rainBlend,    1.0e-6f);
        glide (live.windBlend,    target.windBlend,    1.0e-6f);
        glide (live.windTimbre,   target.windTimbre,   1.0e-6f);
        glide (live.turbulence,   target.turbulence,   1.0e-6f);
        glide (live.pianoLevelDb, target.pianoLevelDb, 1.0e-5f);
        glide (live.masterDb,     target.masterDb,     1.0e-5f);
        glide (live.stormFollow,  target.stormFollow,  1.0e-6f);
    }

    // The gains' one-pole, once per tick; the tick's samples ramp from its start to its end.
    voiceGainRun = voiceGainSmoothed;
    voiceGainSmoothed += (dbToGain (live.pianoLevelDb) - voiceGainSmoothed) * gainCoeff;
    voiceGainStep = (voiceGainSmoothed - voiceGainRun) / (float) kControlBlock;
    masterGainRun = masterGainSmoothed;
    masterGainSmoothed += (dbToGain (live.masterDb) - masterGainSmoothed) * gainCoeff;
    masterGainStep = (masterGainSmoothed - masterGainRun) / (float) kControlBlock;
}

void PetrichorEngine::strikeVoice (PianoVoice& v, int key, float velocity01, const StrikeSettings& s) noexcept
{
    // The voice's next rendered sample is the body's: the strike's body and strike modes land in step with
    // its strings (the body ignores Piano II's strikes). The body keeps the voice's share of its bank for the
    // damper (B18): a new note starts it, a re-strike of the sounding string adds to it.
    const bool fresh = ! (v.isActive() && ! v.isStealing());
    setupSpent += kWorkVoiceStrike;
    v.strike (key, velocity01, s);
    BodyStrike b = v.getBodyStrike();
    b.owner = ownerOf (v);
    b.fresh = fresh;
    body.strike (b);
    if (key >= 0 && key < (int) keyRelease.size())
    {
        auto& k = keyRelease[(size_t) key];
        k.release = v.getBodyRelease();       // the level at the strike (age 0)
        k.strikeClock = clock;
        k.armed = k.release.valid;
    }
}

bool PetrichorEngine::sameSettings (const StrikeSettings& a, const StrikeSettings& b) noexcept
{
    return a.a4Hz == b.a4Hz && a.hammerHardness == b.hammerHardness && a.decayScale == b.decayScale
        && a.unisonCents == b.unisonCents && a.maxDistanceM == b.maxDistanceM && a.absorption == b.absorption
        && a.crackLevel == b.crackLevel && a.multipath == b.multipath && a.rumbleLevel == b.rumbleLevel
        && a.rumbleSeconds == b.rumbleSeconds && a.character == b.character && a.softPedal == b.softPedal;
    // (H1e: not the stereo width. The voice follows the live width every tick, setStereoWidth(), and a stand-in struck at
    // another one is retuned to it on its start tick before it renders: its pan gains and output coefficients are
    // computed again from the same inputs as a strike there would use.)
}

const PianoVoice::BodyStrikeShape& PetrichorEngine::pendingShape (VoiceSlot& slot, const StrikeSettings& s) noexcept
{
    if (! slot.shapeKnown || slot.shapeMultipath != s.multipath || slot.shapeCharacter != s.character)
    {
        slot.shape = PianoVoice::bodyStrikeShape (slot.pendingKey, slot.pendingVelocity, s);
        slot.shapeMultipath = s.multipath;
        slot.shapeCharacter = s.character;
        slot.shapeKnown = true;
    }
    return slot.shape;
}

void PetrichorEngine::strikeEarly (const StrikeSettings& s) noexcept
{
    // A note waiting for a stolen voice starts on the first tick after the fade; its strike is computed now on a
    // stand-in (a copy of the voice as the fade will leave it) and its body strike prepared (its modes staged, its
    // contacts' values computed one per step), so that the tick it starts on only swaps them in. The work is spread
    // evenly over the ticks the fades leave: each tick does at least the largest share any deadline asks for,
    // ceil (the work due by then / the ticks until then), earliest deadline first, the slots in order (all of it
    // deterministic: the schedule follows the engine's state, never the clock).
    int deadline[kMaxVoices];
    int dueWork[kEarlyMaxTicks + 1] {};
    int latest = 0;
    for (int i = 0; i < kMaxVoices; ++i)
    {
        const auto& slot = voices[(size_t) i];
        deadline[i] = 0;
        int work = 0;
        if (slot.early != nullptr)
            work = body.contactsLeft (slot.earlyBody) * PianoBody::kWorkContact;
        else if (slot.hasPending && slot.voice->isActive() && ! slot.earlyFailed)
            work = kWorkVoiceStrike + PianoBody::kWorkStrike   // (H1e: and every contact it will have: parts x taps)
                 + pendingShape (voices[(size_t) i], s).contacts() * PianoBody::kWorkContact;
        if (work <= 0)
            continue;
        // the ticks left before the note's: this one and those the fade still covers
        const int ticks = std::clamp ((slot.voice->stealSamplesLeft() + kControlBlock - 1) / kControlBlock, 1, kEarlyMaxTicks);
        deadline[i] = ticks;
        dueWork[ticks] += work;
        latest = std::max (latest, ticks);
    }
    if (latest == 0)
        return;
    int budget = kEarlyMinWork, due = 0;
    for (int d = 1; d <= latest; ++d)
    {
        due += dueWork[d];
        budget = std::max (budget, (due + d - 1) / d);
    }

    int spent = 0;
    for (int d = 1; d <= latest && spent < budget; ++d)
        for (int i = 0; i < kMaxVoices && spent < budget; ++i)
        {
            if (deadline[i] != d)
                continue;
            auto& slot = voices[(size_t) i];
            if (slot.early == nullptr)
            {
                if (spareCount <= 0 || slot.earlyFailed)
                    continue;
                // H1e: only when the body has room for it now (else tried again on the next tick): no strike for nothing.
                const auto& shape = pendingShape (slot, s);
                if (shape.parts > 0 && ! body.canPrepare (shape.anchor, shape.parts, shape.taps))
                    continue;
                PianoVoice* const stand = spares[(size_t) --spareCount];
                stand->standInFor (*slot.voice);
                setupSpent += kWorkVoiceStrike;
                stand->strike (slot.pendingKey, slot.pendingVelocity, s);
                BodyStrike b = stand->getBodyStrike();
                b.owner = i;
                b.fresh = true;   // (the stolen voice is silent when it starts)
                const int h = body.prepareStrike (b);
                if (h == -1)
                {
                    // (canPrepare() said there was room: not expected.) Struck when it starts, as usual, never again
                    // ahead; the strike's work is spent.
                    spares[(size_t) spareCount++] = stand;
                    slot.earlyFailed = true;
                    spent += kWorkVoiceStrike;
                    continue;
                }
                slot.early = stand;
                slot.earlyBody = h;
                slot.earlyKey = slot.pendingKey;
                slot.earlyVelocity = slot.pendingVelocity;
                slot.earlySettings = s;
                spent += kWorkVoiceStrike + PianoBody::kWorkStrike;
            }
            while (slot.earlyBody >= 0 && spent < budget && body.prepareContact (slot.earlyBody))
                spent += PianoBody::kWorkContact;   // (the body counts it in its work too)
        }
}

void PetrichorEngine::commitEarly (VoiceSlot& slot) noexcept
{
    // As strikeVoice() at this moment: the stand-in (struck as the voice would be now) takes the voice's place.
    PianoVoice* const old = slot.voice;
    slot.voice = slot.early;
    slot.early = nullptr;
    slot.voice->takeWindLfo (*old);
    spares[(size_t) spareCount++] = old;
    if (slot.earlyBody >= 0)
        body.commitStrike (slot.earlyBody);
    slot.earlyBody = -1;
    const int key = slot.voice->getKey();
    if (key >= 0 && key < (int) keyRelease.size())
    {
        auto& k = keyRelease[(size_t) key];
        k.release = slot.voice->getBodyRelease();
        k.strikeClock = clock;
        k.armed = k.release.valid;
    }
}

void PetrichorEngine::dropEarly (VoiceSlot& slot) noexcept
{
    if (slot.early != nullptr)
        spares[(size_t) spareCount++] = slot.early;
    slot.early = nullptr;
    if (slot.earlyBody >= 0)
        body.cancelStrike (slot.earlyBody);
    slot.earlyBody = -1;
}

int PetrichorEngine::findVoiceForKey (int key) const noexcept
{
    for (int i = 0; i < kMaxVoices; ++i)
    {
        const auto& slot = voices[(size_t) i];
        if (slot.hasPending && slot.pendingKey == key)
            return i;
        if (! slot.hasPending && slot.voice->isActive() && ! slot.voice->isStealing() && slot.voice->getKey() == key)
            return i;
    }
    return -1;
}

int PetrichorEngine::findFreeOrStealVoice() noexcept
{
    for (int i = 0; i < kMaxVoices; ++i)
        if (! voices[(size_t) i].voice->isActive() && ! voices[(size_t) i].hasPending)
            return i;

    // Steal by kinetic energy: the quietest released string goes first, then the quietest held one.
    int best = -1;
    float bestEnergy = 0.0f;
    for (int pass = 0; pass < 2 && best < 0; ++pass)
    {
        for (int i = 0; i < kMaxVoices; ++i)
        {
            const auto& slot = voices[(size_t) i];
            if (slot.hasPending || slot.voice->isStealing())
                continue;
            if (pass == 0 && slot.keyHeld)
                continue;
            const float e = slot.voice->getEnergy();
            if (best < 0 || e < bestEnergy)
            {
                best = i;
                bestEnergy = e;
            }
        }
    }

    if (best < 0) // everything is already being stolen: queue behind the first slot
        best = 0;

    voices[(size_t) best].voice->beginSteal();
    return best;
}

void PetrichorEngine::noteOn (int midiKey, int midiVelocity) noexcept
{
    if (midiVelocity <= 0)
    {
        noteOff (midiKey);
        return;
    }

    const float velocity01 = clampf ((float) midiVelocity / 127.0f, 0.0f, 1.0f);
    // The storm follows the playing: one deposit per note-on event (never per strike), consumed by the next tick.
    activityPending += atmos::playingWeight (velocity01) / atmos::kFollowRateSeconds;
    if (fadeLeft > 0)
        allSoundOff();   // a new note ends a fade-out at once
    if (midiKey >= 0 && midiKey < (int) keyRelease.size())
    {
        keyRelease[(size_t) midiKey].held = true;
        keyRelease[(size_t) midiKey].armed = false;   // re-armed when this strike lands
    }
    int index = findVoiceForKey (midiKey);

    if (index >= 0 && ! voices[(size_t) index].hasPending)
    {
        // Re-striking a sounding string adds to its motion (linear superposition).
        strikeVoice (*voices[(size_t) index].voice, midiKey, velocity01, makeStrikeSettings());
    }
    else
    {
        if (index < 0)
            index = findFreeOrStealVoice();

        auto& slot = voices[(size_t) index];
        if (slot.voice->isActive())
        {
            slot.hasPending = true;
            slot.earlyFailed = slot.shapeKnown = false;
            slot.pendingKey = midiKey;
            slot.pendingVelocity = velocity01;
        }
        else
        {
            slot.hasPending = false;
            strikeVoice (*slot.voice, midiKey, velocity01, makeStrikeSettings());
        }
    }

    auto& slot = voices[(size_t) index];
    slot.keyHeld = true;
    slot.startOrder = ++noteCounter;

    telemetry.strikeCount++;
    telemetry.lastStrikeKey = (float) midiKey;
    telemetry.lastStrikeVelocity = (float) midiVelocity;
    telemetry.lastStrikeDistance = atmos::velocityToDistance ((float) midiVelocity, params.stormDistanceM);
}

void PetrichorEngine::noteOff (int midiKey) noexcept
{
    DenormalGuard denormalGuard;   // as process(): a set-up outside it must not crawl through subnormal values
    for (auto& slot : voices)
    {
        const bool matches = slot.hasPending ? slot.pendingKey == midiKey
                                             : (slot.voice->isActive() && slot.voice->getKey() == midiKey);
        if (! matches || ! slot.keyHeld)
            continue;

        slot.keyHeld = false;
        if (! sustainPedal && ! slot.hasPending)
            releaseVoice (slot);
    }
    if (midiKey < 0 || midiKey >= (int) keyRelease.size())
        return;
    keyRelease[(size_t) midiKey].held = false;
    if (! sustainPedal)
        playKeyRelease (midiKey);   // when no voice played it (still armed)
}

void PetrichorEngine::releaseVoice (VoiceSlot& slot) noexcept
{
    auto& v = *slot.voice;
    if (! v.isActive() || v.isReleased())
        return;
    // H1c: past the tick's first kExactReleasesPerTick, the body streams the release and damps the bank late.
    const bool bulk = releasesThisTick++ >= kExactReleasesPerTick;
    body.release (v.getBodyRelease(), bulk);
    if (v.getKey() >= 0 && v.getKey() < (int) keyRelease.size())
        keyRelease[(size_t) v.getKey()].armed = false;
    v.startDamper();
    // the SFZ fades the whole note: the voice's share of the body bank too
    if (bulk)
        body.dampLater (ownerOf (v), v.getKey());
    else
        body.damp (ownerOf (v), v.getKey());
}

int PetrichorEngine::ownerOf (const PianoVoice& v) const noexcept
{
    for (int i = 0; i < kMaxVoices && i < PianoBody::kMaxOwners; ++i)
        if (voices[(size_t) i].voice == &v)
            return i;
    return -1;
}

void PetrichorEngine::playKeyRelease (int key) noexcept
{
    auto& k = keyRelease[(size_t) key];
    if (! k.armed)
        return;
    k.armed = false;
    BodyRelease r = k.release;
    r.age ((double) (clock - k.strikeClock) / sampleRate);
    body.release (r, releasesThisTick++ >= kExactReleasesPerTick);
}

void PetrichorEngine::setSustainPedal (bool down) noexcept
{
    DenormalGuard denormalGuard;   // as process(): a set-up outside it must not crawl through subnormal values
    // Piano I's pedal sound on each edge (the SFZ's pedalD at CC64 127, pedalU at 0): one of the recordings'
    // variants of that kind, chosen by the seeded generator, at its volume x (1 - c) x the global gain.
    const float pianoI = 1.0f - clampf (params.character, 0.0f, 1.0f);
    const auto& pm = PianoModel::instance();
    if (! down && sustainPedal)
        body.liftPedal();
    if (down != sustainPedal && pianoI > 0.0f && pm.pedalTables() > 0)
    {
        const int kind = down ? PianoModel::kPedalDown : PianoModel::kPedalUp;
        int count = 0;
        for (int t = 0; t < pm.pedalTables(); ++t)
            count += pm.pedalKind (t) == kind ? 1 : 0;
        if (count > 0)
        {
            int pick = (int) (pedalRng.nextU32() % (uint32_t) count);
            for (int t = 0; t < pm.pedalTables(); ++t)
                if (pm.pedalKind (t) == kind && pick-- == 0)
                {
                    body.pedal (t, pianoI * dbToGain (PianoVoice::modelGainDb() + pm.pedalVolumeDb (t)));
                    break;
                }
        }
    }

    sustainPedal = down;
    if (down)
        return;

    for (auto& slot : voices)
        if (! slot.keyHeld && ! slot.hasPending && slot.voice->isActive())
            releaseVoice (slot);
    for (int key = 0; key < (int) keyRelease.size(); ++key)
        if (! keyRelease[(size_t) key].held)
            playKeyRelease (key);
}

void PetrichorEngine::allNotesOff() noexcept
{
    DenormalGuard denormalGuard;   // as process(): a set-up outside it must not crawl through subnormal values
    if (sustainPedal)
        body.liftPedal();
    sustainPedal = softPedal = false;
    for (auto& slot : voices)
    {
        slot.keyHeld = false;
        slot.hasPending = slot.earlyFailed = false;
        releaseVoice (slot);
    }
    for (int key = 0; key < (int) keyRelease.size(); ++key)
    {
        keyRelease[(size_t) key].held = false;
        playKeyRelease (key);
    }
}

void PetrichorEngine::fadeSoundOff() noexcept
{
    if (fadeLeft > 0)
        return;
    // The state a note-off would leave is set now (nothing is held, nothing queued, no pedal); the sound goes
    // with the fade, then allSoundOff() clears the voices, the body and the combs.
    for (auto& slot : voices)
        slot.keyHeld = slot.hasPending = slot.earlyFailed = false;
    keyRelease.fill (KeyRelease{});
    sustainPedal = softPedal = false;
    fadeLength = fadeLeft = std::max (1, (int) std::lround ((double) kSoundOffFadeSeconds * sampleRate));
}

int PetrichorEngine::getPendingNotes() const noexcept
{
    int n = 0;
    for (const auto& slot : voices)
        n += slot.hasPending ? 1 : 0;
    return n;
}

void PetrichorEngine::allSoundOff() noexcept
{
    fadeLeft = 0;
    for (auto& slot : voices)
    {
        dropEarly (slot);
        slot.voice->kill();
        slot.keyHeld = slot.hasPending = slot.earlyFailed = false;
    }
    keyRelease.fill (KeyRelease{});
    body.clear();
    sympathetic.clear();
    sustainPedal = softPedal = false;
}

//==============================================================================
void PetrichorEngine::updateActivity (float dt) noexcept
{
    if (! (activityPending > 0.0f) && ! (noteRate > 0.0f) && ! (activity > 0.0f))
        return;   // at rest (nothing played, or calmed to exactly 0)
    // rho <- rho e^(-dt/tau_rho) + P; A -> 1 - e^(-rho/rho_0), rising with tau_up, falling with tau_down.
    noteRate = noteRate * std::exp (-dt / atmos::kFollowRateSeconds) + activityPending;
    activityPending = 0.0f;
    const float target = atmos::playingActivityTarget (noteRate);
    const float tau = target > activity ? atmos::kFollowRiseSeconds : atmos::kFollowFallSeconds;
    activity += (target - activity) * (1.0f - std::exp (-dt / tau));
    // No denormal tail: below 1e-7 both land exactly on 0.
    if (noteRate < 1.0e-7f)
        noteRate = 0.0f;
    if (activity < 1.0e-7f)
        activity = 0.0f;
}

void PetrichorEngine::controlTick (float dt) noexcept
{
    advanceSmoothing (dt);
    updateActivity (dt);
    wind.setParameters (atmos::stormFollowWind (params.windSpeedMs, live.stormFollow, activity), live.turbulence,
                        params.gustLengthM);
    const WindState& ws = wind.tick (dt);

    // What the rain hears of the piano: envelope (fast attack, slow release) and spectral centre.
    if (followSamples > 0)
    {
        const float rms = (float) std::sqrt (followEnergy / followSamples);
        const float target = rms / kFollowReference;
        const float tc = target > pianoFollow.envelope ? 0.01f : 0.3f;
        pianoFollow.envelope += (target - pianoFollow.envelope) * (1.0f - std::exp (-dt / tc));

        if (followEnergy > 1.0e-12)
        {
            // RMS frequency: sqrt(E[x'^2] / E[x^2]) * fs / 2 pi.
            const float centroid = (float) std::sqrt (followSlopeEnergy / followEnergy) * (float) sampleRate / kTwoPi;
            pianoFollow.centroidHz += (centroid - pianoFollow.centroidHz) * (1.0f - std::exp (-dt / 0.1f));
        }
        followEnergy = followSlopeEnergy = 0.0;
        followSamples = 0;
    }

    RainSettings rs;
    rs.baseRateMMh = atmos::stormFollowRain (params.rainRateMMh, live.stormFollow, activity);
    rs.coupling    = params.rainCoupling;
    rs.level       = live.rainLevel;
    rs.surface     = params.rainSurface;
    rs.overlay     = overlayAmount (live.rainBlend);
    rs.fuse        = fuseAmount (live.rainBlend);
    rs.follow      = params.rainFollow;
    rain.controlTick (ws, rs, pianoFollow, dt);

    air.controlTick (ws, params.windAir * overlayAmount (live.windBlend), dt);

    // Free strings ring along with the grand (I); a Rhodes (II) has none. With the pedal up only the undamped
    // strings are free, and Piano I's measured body bank already holds them: the combs' pedal-up share is 0 for I.
    sympathetic.setTuning (live.tuningA4Hz, kControlBlock);
    sympathetic.setState (live.resonance * (1.0f - clampf (live.character, 0.0f, 1.0f)), sustainPedal, dt,
                          0.25f * clampf (live.character, 0.0f, 1.0f));

    VoiceWindSettings vw;
    vw.fuse   = fuseAmount (live.windBlend);
    vw.pitch  = params.windPitch;
    vw.timbre = live.windTimbre;
    const float rainKick = rain.getFusedKickCents();

    const StrikeSettings strikeSettings = makeStrikeSettings();

    body.setStereoWidth (live.stereoWidth);
    body.controlTick();

    for (auto& slot : voices)
    {
        if (slot.hasPending && ! slot.voice->isActive())
        {
            slot.hasPending = false;
            slot.earlyFailed = false;
            if (slot.early != nullptr && slot.earlyKey == slot.pendingKey && slot.earlyVelocity == slot.pendingVelocity
                && sameSettings (slot.earlySettings, strikeSettings))
                commitEarly (slot);   // H1c: struck during the fade, exactly as now
            else
            {
                dropEarly (slot);
                strikeVoice (*slot.voice, slot.pendingKey, slot.pendingVelocity, strikeSettings);
            }
            if (! slot.keyHeld && ! sustainPedal)
                releaseVoice (slot);
        }
        else if (slot.early != nullptr && ! slot.hasPending)
            dropEarly (slot);         // (its note was cancelled)

        if (slot.voice->isActive())
        {
            slot.voice->setStereoWidth (live.stereoWidth);
            slot.voice->controlTick (ws, vw, rainKick, dt);
        }
    }

    // The drops of this tick, drawn once per tick (whatever the host's block sizes): fused, they land on the
    // strings now; overlaid, render() spawns each on its sample.
    numDropEvents = rain.beginBlock (kControlBlock);
    landDrops();

    // H1c: the notes waiting for stolen voices are struck ahead, during the fades, a few per tick.
    strikeEarly (strikeSettings);

    // H1e: the pool modes this tick's streamed releases staged (a pending note released at its start, past the tick's
    // first two releases) join the pool now, before the tick renders: each on its own sample, whatever the host's blocks.
    body.flushStaged();

    // H1c: this tick's set-up work, with the events before it.
    setupSpent += body.takeWork();
    setupPeak = std::max (setupPeak, setupSpent);
    setupSpent = 0;
    releasesThisTick = 0;
}

void PetrichorEngine::landDrops() noexcept
{
    // Fused rain: every ringing string feels each drop, as a detune kick on the partials in the drop's
    // impact band (PianoVoice::rainDrop), each string with its own sign, so the shimmer's depth does not
    // depend on how many notes sound. On standing water (puddles) a drop entrains a bubble whose Minnaert
    // tone glides upward: with the overlay's bubble odds (surface x 0.45 for drops over 1 mm, x 0.1 below)
    // the kick goes sharp; otherwise its sign is random. The kicks add no energy to the strings.
    if (! (rain.getFusedKickCents() > 0.0f) || numDropEvents <= 0)
        return;

    const float surface = clampf (params.rainSurface, 0.0f, 1.0f);
    const DropEvent* events = rain.getEvents();
    for (int e = 0; e < numDropEvents; ++e)
    {
        const float strength = RainTexture::fusedDropStrength (events[e].amount);
        const float bubbleOdds = surface * (events[e].diameter > 1.0f ? 0.45f : 0.1f);
        for (auto& slot : voices)
        {
            if (! slot.voice->isActive() || slot.voice->isStealing())
                continue;
            const bool bubble = dropRng.uniform() < bubbleOdds;
            const float sign = (bubble || dropRng.uniform() < 0.5f) ? 1.0f : -1.0f;
            slot.voice->rainDrop (sign * strength, events[e].centreHz);
        }
    }
}

void PetrichorEngine::renderBlock (float* left, float* right, int n) noexcept
{
    std::fill (left, left + n, 0.0f);
    std::fill (right, right + n, 0.0f);
    std::fill (pianoLeft.begin(), pianoLeft.begin() + n, 0.0f);
    std::fill (pianoRight.begin(), pianoRight.begin() + n, 0.0f);

    // This chunk's share of the tick's gain ramps.
    for (int i = 0; i < n; ++i)
    {
        voiceGains[(size_t) i] = voiceGainRun;
        voiceGainRun += voiceGainStep;
        masterGains[(size_t) i] = masterGainRun;
        masterGainRun += masterGainStep;
    }
    const float* vg = voiceGains.data();

    for (auto& slot : voices)
    {
        auto& v = *slot.voice;
        if (! v.isActive())
            continue;

        // Each voice is stereo: I carries the recorded image, II its key pan and mode-pair width.
        v.render (voiceLeft.data(), voiceRight.data(), n);

        for (int i = 0; i < n; ++i)
        {
            pianoLeft[(size_t) i]  += voiceLeft[(size_t) i] * vg[i];
            pianoRight[(size_t) i] += voiceRight[(size_t) i] * vg[i];
        }
    }

    // Piano I's body and strike modes (shared by every voice), at the voices' level.
    if (! body.isIdle())
    {
        body.render (bodyLeft.data(), bodyRight.data(), n);
        for (int i = 0; i < n; ++i)
        {
            pianoLeft[(size_t) i]  += bodyLeft[(size_t) i] * vg[i];
            pianoRight[(size_t) i] += bodyRight[(size_t) i] * vg[i];
        }
    }

    // Sympathetic strings ring along with the dry piano.
    for (int i = 0; i < n; ++i)
        pianoMono[(size_t) i] = 0.5f * (pianoLeft[(size_t) i] + pianoRight[(size_t) i]);
    sympathetic.process (pianoMono.data(), pianoLeft.data(), pianoRight.data(), n);

    // CC120: the whole piano bus (voices, body, combs) fades out, a raised cosine from the first sample after the
    // event; the weather (rain, wind) is added after it and goes on.
    if (fadeLeft > 0)
    {
        for (int i = 0; i < n; ++i)
        {
            const float g = 0.5f + 0.5f * std::cos (kPi * (float) (fadeLength - fadeLeft + i) / (float) fadeLength);
            pianoLeft[(size_t) i]  *= g;
            pianoRight[(size_t) i] *= g;
        }
    }

    // Rain overlay goes straight to the mix (fused rain lives inside the voices, as detune kicks).
    rain.render (left, right, n);

    for (int i = 0; i < n; ++i)
    {
        const float pl = pianoLeft[(size_t) i], pr = pianoRight[(size_t) i];

        // Measure the dry piano for the rain's follow envelope and spectral centre.
        const float mono = 0.5f * (pl + pr);
        const float slope = mono - followPrevious;
        followPrevious = mono;
        followEnergy += (double) mono * mono;
        followSlopeEnergy += (double) slope * slope;

        left[i]  += pl;
        right[i] += pr;
    }
    followSamples += n;

    air.render (left, right, n);

    // Master gain with a soft knee above -2 dBFS.
    const float* mg = masterGains.data();

    auto shape = [] (float x) noexcept
    {
        constexpr float knee = 0.8f;
        const float a = std::abs (x);
        if (a <= knee)
            return x;
        const float y = knee + (1.0f - knee) * std::tanh ((a - knee) / (1.0f - knee));
        return x < 0.0f ? -y : y;
    };

    for (int i = 0; i < n; ++i)
    {
        left[i]  = shape (left[i] * mg[i]);
        right[i] = shape (right[i] * mg[i]);
    }
}

void PetrichorEngine::process (float* left, float* right, int numSamples) noexcept
{
    DenormalGuard denormalGuard;
    const float controlDt = (float) kControlBlock / (float) sampleRate;
    body.flushStaged();   // H1c: the pool modes the events' streamed releases staged (none for the exact ones)

    int done = 0;
    while (done < numSamples)
    {
        if (samplesUntilControl <= 0)
        {
            controlTick (controlDt);
            samplesUntilControl = kControlBlock;
        }

        int chunk = std::min (numSamples - done, samplesUntilControl);
        if (fadeLeft > 0)
            chunk = std::min (chunk, fadeLeft);   // the fade ends on its own sample, whatever the host's blocks
        renderBlock (left + done, right + done, chunk);
        done += chunk;
        clock += (uint64_t) chunk;
        samplesUntilControl -= chunk;

        // The end of a tick: Piano I's modes are pulled back onto their exact poles here (or already were, in
        // render(), when the tick was rendered whole), never at a host's split point.
        if (samplesUntilControl == 0)
        {
            for (auto& slot : voices)
                slot.voice->correctPoles();
            body.correctPoles();
        }

        if (fadeLeft > 0 && (fadeLeft -= chunk) == 0)
            allSoundOff();
    }

    // Telemetry for the visualiser.
    const auto& ws = wind.current();
    telemetry.windSpeed   = ws.speed;
    telemetry.windGust    = ws.gust;
    telemetry.gustFactor  = ws.gustFactor;
    telemetry.rainRate    = rain.getRainRate();
    telemetry.lambda      = rain.getLambda();
    telemetry.grainRate   = rain.getGrainRate();
    telemetry.meanDropMM  = rain.getMeanDiameter();
    telemetry.impactSpeed = rain.getMeanImpactSpeed();

    int active = 0;
    std::array<float, 88> levels {};
    for (const auto& slot : voices)
    {
        if (! slot.voice->isActive())
            continue;
        ++active;
        const int k = slot.voice->getKey() - 21;
        if (k >= 0 && k < 88)
            levels[(size_t) k] = std::max (levels[(size_t) k], slot.voice->getLevel());
    }
    telemetry.activeVoices = active;
    telemetry.keyLevels = levels;
}

} // namespace petrichor
