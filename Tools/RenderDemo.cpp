// Offline renderer: plays scripted performances through the engine and writes WAV files.
//   PetrichorRender <output-dir>            render the demo pieces
//   PetrichorRender --calibrate [I/II] [step] print per-key loudness at a fixed velocity (0 = I, 1 = II), every step keys, and their mean
//                                           (a crude RMS meter; Piano II's loudness is checked by Tools/check_loudness.py)
//   PetrichorRender --note <key> <velocity> <seconds> <out.wav> [character] [resonance] [width] [settled] [masterDb]
//                                           one bare note, for measurement (after 10 ms of silence, so the onset
//                                           can be trimmed like a recording's): factory defaults with the weather off (wind,
//                                           rain, crack, air absorption, rumble = 0), stereo width as given (default: the
//                                           factory 0.7); settled = 1 starts the engine at these settings instead of
//                                           gliding from the factory master level (-2 dB) over the first ~50 ms (null
//                                           tests); masterDb (default 0) leaves headroom under the master's soft knee
//   PetrichorRender --model-gain            prints Piano I's global gain (dB) from the model's recording units
//   PetrichorRender --events <events.txt> <seconds> <out.wav> [character] [masterDb] [width]   a short passage with the
//                                           same bare settings as --note; one event per line `time_s key velocity duration_s`
//                                           (# comments allowed), note-on at time_s, note-off duration_s later, both
//                                           sample-accurate (used by Tools/abtest for the blind A/B page); a line
//                                           `pedal time_s 1|0` presses or lifts the sustain pedal at time_s. Given masterDb
//                                           (default 0) the engine starts settled at these settings (no glide from the
//                                           factory master) and width (default: the factory 0.7) sets the stereo width:
//                                           Tools/check_loudness.py renders its passages below the master's soft knee
//   PetrichorRender --body-release <key> <seconds> <out.wav> [gain]   Piano I's release noise for <key> alone (PianoBody,
//                                           gain 1: recording units, as recorded in rel<n>), starting at sample 0
//   PetrichorRender --body-pedal <table> <seconds> <out.wav> [gain]   PEDL table <table> alone (recording units), from
//                                           sample 0 (both for Tools/hybrid/compare_release.py; a gain under 1 keeps a
//                                           synthesis that peaks over full scale out of the WAV's clip)
// --note and --events read switches from the environment, the same as Tools/hybrid/render_model.py's:
//   PETRICHOR_BODY=off    without Piano I's body bank (class G)      PETRICHOR_STRIKE=off   without its strike modes (K)
//   PETRICHOR_RELEASE=off without Piano I's release noise            PETRICHOR_PEDAL=off    without its pedal sound
//   PETRICHOR_HARM=off    without its release string resonance       PETRICHOR_DAMPBANK=off the dampers leave the body bank
// (Tools/hybrid/null_test.py --classes strings uses the first two to isolate the strings).
// The demos read one more: PETRICHOR_STORM_FOLLOW=<0..1> sets storm_follow in every demo (unset: each demo's own, the
// factory 0.5 for 01-07); PETRICHOR_STORM_FOLLOW=0 renders the demos as before the storm followed the playing.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

#include "../Source/DSP/PetrichorEngine.h"
#include "WavWriter.h"

using namespace petrichor;

namespace
{
constexpr int kSampleRate = 48000;
constexpr double kBareNotePreroll = 0.010;   // s of silence before a bare note's note-on (--note)

struct Event
{
    double time;
    enum Type { On, Off, PedalDown, PedalUp } type;
    int key = 0, velocity = 0;
};

struct Score
{
    std::vector<Event> events;

    void note (double t, int key, int velocity, double duration)
    {
        events.push_back ({ t, Event::On, key, velocity });
        events.push_back ({ t + duration, Event::Off, key, 0 });
    }

    /** Rolled chord: notes enter low to high, `roll` seconds apart. */
    void chord (double t, std::initializer_list<int> keys, int velocity, double duration, double roll = 0.02, int velocitySpread = 6)
    {
        int i = 0;
        for (int k : keys)
        {
            const int v = std::clamp (velocity + ((i * 7) % (2 * velocitySpread + 1)) - velocitySpread, 1, 127);
            note (t + roll * i, k, v, duration - roll * i);
            ++i;
        }
    }

    void pedal (double t, bool down) { events.push_back ({ t, down ? Event::PedalDown : Event::PedalUp }); }

    /** Lift and re-catch the pedal, as a pianist does at a harmony change. */
    void pedalChange (double t) { pedal (t - 0.02, false); pedal (t + 0.06, true); }
};

using Automation = std::function<void (double, EngineParams&)>;

/** PETRICHOR_STORM_FOLLOW: storm_follow for every demo, or a negative value when unset. */
float stormFollowOverride()
{
    const char* v = std::getenv ("PETRICHOR_STORM_FOLLOW");
    return v != nullptr && *v != '\0' ? std::clamp ((float) std::atof (v), 0.0f, 1.0f) : -1.0f;
}

void renderScore (const std::string& path, Score score, double seconds, const EngineParams& demoBase, const Automation& automate = {})
{
    std::stable_sort (score.events.begin(), score.events.end(), [] (const Event& a, const Event& b) { return a.time < b.time; });
    const float follow = stormFollowOverride();
    EngineParams base = demoBase;
    if (follow >= 0.0f)
        base.stormFollow = follow;

    PetrichorEngine engine;
    engine.prepare (kSampleRate, 256);
    engine.setParams (base);

    const size_t total = (size_t) (seconds * kSampleRate);
    std::vector<float> left (total), right (total);
    size_t next = 0, pos = 0;
    constexpr size_t block = 64;

    float peak = 0.0f;
    while (pos < total)
    {
        const double now = (double) pos / kSampleRate;
        if (automate)
        {
            EngineParams p = base;
            automate (now, p);
            if (follow >= 0.0f)
                p.stormFollow = follow;
            engine.setParams (p);
        }

        while (next < score.events.size() && score.events[next].time <= now)
        {
            const auto& e = score.events[next++];
            switch (e.type)
            {
                case Event::On:        engine.noteOn (e.key, e.velocity); break;
                case Event::Off:       engine.noteOff (e.key); break;
                case Event::PedalDown: engine.setSustainPedal (true); break;
                case Event::PedalUp:   engine.setSustainPedal (false); break;
            }
        }

        const int n = (int) std::min (block, total - pos);
        engine.process (left.data() + pos, right.data() + pos, n);
        for (int i = 0; i < n; ++i)
            peak = std::max ({ peak, std::abs (left[pos + (size_t) i]), std::abs (right[pos + (size_t) i]) });
        pos += (size_t) n;
    }

    // Short fade at the very end.
    const size_t fade = std::min (total, (size_t) (0.5 * kSampleRate));
    for (size_t i = 0; i < fade; ++i)
    {
        const float g = (float) i / (float) fade;
        left[total - 1 - i] *= g;
        right[total - 1 - i] *= g;
    }

    if (tools::writeWav24 (path, left, right, kSampleRate))
        std::printf ("wrote %s  (%.1f s, peak %.1f dBFS)\n", path.c_str(), seconds, 20.0 * std::log10 (std::max (peak, 1.0e-9f)));
    else
        std::printf ("FAILED to write %s\n", path.c_str());
}

//==============================================================================
// 1. Same chord, five velocities: from an overhead crack to a far-off roll.
void velocityIsDistance (const std::string& dir)
{
    Score s;
    const int velocities[] = { 127, 100, 72, 44, 18 };
    double t = 0.3;
    for (int v : velocities)
    {
        s.chord (t, { 38, 45, 50, 57, 62, 65 }, v, 2.4, 0.0, 0);
        t += 4.2;
    }

    EngineParams p;
    p.windSpeedMs = 4.0f;
    p.rainRateMMh = 2.0f;
    p.rainLevel = 0.2f;
    p.windAir = 0.05f;
    p.rumbleMix = 0.5f;
    p.crackLevel = 0.7f;
    renderScore (dir + "/01_velocity_is_distance.wav", s, t + 3.0, p);
}

// 2. Wind, Overlay -> Fuse: the same held chords while the blend sweeps from the audible wind
//    layer (0-8 s) into the notes themselves (pitch bending like an Aeolian tone, timbre sweeping).
void windOverlayToFuse (const std::string& dir)
{
    Score s;
    const double bar = 8.0;
    for (int i = 0; i < 4; ++i)
    {
        const double t = 0.4 + bar * i;
        if (i > 0) s.pedalChange (t); else s.pedal (0.0, true);
        s.chord (t, { 38, 45, 53, 57, 62, 69 }, 66, bar, 0.05);
        s.note (t + 4.0, i % 2 ? 81 : 76, 58, 4.0);
    }
    s.pedal (bar * 4 + 0.4, false);

    EngineParams p;
    p.sustain = 2.4f;
    p.windSpeedMs = 14.0f;
    p.turbulence = 0.7f;
    p.gustLengthM = 6.0f;
    p.windPitch = 0.4f;
    p.windTimbre = 0.7f;
    p.windAir = 0.45f;
    p.rainLevel = 0.0f;
    p.rumbleMix = 0.3f;

    renderScore (dir + "/02_wind_overlay_to_fuse.wav", s, bar * 4 + 4.0, p, [bar] (double t, EngineParams& q) {
        q.windBlend = (float) std::clamp ((t - bar) / (bar * 2.0), 0.0, 1.0);
    });
}

// 3. Rain, Overlay -> Fuse: a slow phrase while the blend sweeps from a rain layer that follows
//    the piano (0-8 s) to rain that only exists inside the notes (from ~24 s).
void rainOverlayToFuse (const std::string& dir)
{
    Score s;
    const double bar = 4.0;
    const std::initializer_list<int> chords[4] = { { 45, 52, 60, 64 }, { 41, 48, 57, 60 }, { 43, 50, 59, 62 }, { 40, 47, 55, 59 } };
    s.pedal (0.0, true);
    for (int i = 0; i < 8; ++i)
    {
        const double t = 0.4 + bar * i;
        if (i > 0) s.pedalChange (t);
        s.chord (t, chords[i % 4], 72, bar, 0.04);
        s.note (t + 2.0, 72 + (i % 3) * 2, 64, 2.0);
    }
    s.pedal (bar * 8 + 0.4, false);

    EngineParams p;
    p.sustain = 1.8f;
    p.windSpeedMs = 9.0f;
    p.turbulence = 0.6f;
    p.windBlend = 1.0f;
    p.rainRateMMh = 18.0f;
    p.rainCoupling = 0.8f;
    p.rainLevel = 0.55f;
    p.rainSurface = 0.4f;
    p.rainFollow = 0.8f;
    p.rumbleMix = 0.3f;

    renderScore (dir + "/03_rain_overlay_to_fuse.wav", s, bar * 8 + 4.0, p, [bar] (double t, EngineParams& q) {
        q.rainBlend = (float) std::clamp ((t - 2.0 * bar) / (bar * 4.0), 0.0, 1.0);
    });
}

// 3. A short storm prelude in D minor.
void stormPrelude (const std::string& dir)
{
    Score s;
    const double bar = 3.6;
    double t = 0.4;

    struct Harmony { std::initializer_list<int> left; std::initializer_list<int> right; };
    const Harmony harmonies[] = {
        { { 38, 45, 53 }, { 57, 62, 64, 69 } },  // Dm(add9)
        { { 34, 41, 50 }, { 57, 60, 65, 69 } },  // Bbmaj7
        { { 31, 38, 46 }, { 53, 57, 62, 65 } },  // Gm9
        { { 33, 40, 49 }, { 55, 61, 64, 67 } },  // A7
    };
    const int melody[2][8] = {
        { 69, 72, 74, 76, 77, 76, 74, 72 },
        { 81, 79, 77, 76, 74, 73, 76, 69 },
    };

    s.pedal (0.0, true);
    for (int pass = 0; pass < 2; ++pass)
    {
        for (int h = 0; h < 4; ++h)
        {
            if (t > 0.5)
                s.pedalChange (t);

            const int baseVel = pass == 0 ? 34 + 6 * h : 58 + 8 * h;
            s.chord (t, harmonies[h].left, baseVel, bar, 0.06);
            s.chord (t + bar * 0.5, harmonies[h].right, baseVel - 8, bar * 0.5, 0.05);

            // Melody: two notes per bar.
            const int mv = pass == 0 ? 50 : 82;
            s.note (t + 0.02, melody[pass][h * 2], mv, bar * 0.5);
            s.note (t + bar * 0.5 + 0.02, melody[pass][h * 2 + 1], mv - 6, bar * 0.5);
            t += bar;
        }

        if (pass == 0)
        {
            // The strike: a fortissimo low octave right overhead.
            s.pedalChange (t);
            s.chord (t, { 26, 38 }, 127, 2.2, 0.0, 0);
            s.note (t + 1.3, 86, 26, 1.0);
            s.note (t + 1.9, 81, 20, 1.0);
            t += 3.6;
        }
    }

    // Coda: distant rumbles under a high, soft Dm.
    s.pedalChange (t);
    s.chord (t, { 26, 38, 45 }, 22, 6.0, 0.15);
    s.chord (t + 0.8, { 74, 77, 81, 86 }, 30, 6.0, 0.22);
    s.pedal (t + 9.0, false);

    EngineParams p;
    p.sustain = 1.4f;
    p.rumbleMix = 0.42f;
    p.rumbleDecayS = 6.0f;
    p.crackLevel = 0.6f;
    p.turbulence = 0.45f;
    p.windTimbre = 0.5f;
    p.windAir = 0.25f;
    p.rainCoupling = 0.75f;
    p.rainLevel = 0.4f;
    p.rainSurface = 0.45f;

    const double end = t + 10.0;
    renderScore (dir + "/04_storm_prelude.wav", s, end, p, [end] (double now, EngineParams& q) {
        const double x = std::min (1.0, now / (end * 0.6));
        q.windSpeedMs = (float) (4.0 + 12.0 * x);
        q.rainRateMMh = (float) (3.0 + 25.0 * x);
    });
}

// 4. The bare instrument: no weather, moderate rumble off.
void dryPiano (const std::string& dir)
{
    Score s;
    double t = 0.3;
    for (int k : { 21, 33, 45, 57, 69, 81, 93, 105 })
    {
        s.note (t, k, 90, 1.6);
        t += 1.8;
    }
    for (int v : { 20, 45, 70, 95, 120 })
    {
        s.chord (t, { 48, 55, 64, 72 }, v, 1.8, 0.0, 0);
        t += 2.2;
    }

    EngineParams p;
    p.windSpeedMs = 0.0f;
    p.windAir = 0.0f;
    p.rainLevel = 0.0f;
    p.rumbleMix = 0.15f;
    p.crackLevel = 0.4f;
    renderScore (dir + "/05_dry_piano.wav", s, t + 2.0, p);
}

// 6. Piano I -> II: the same phrase as the measured grand (I), halfway, and the Rhodes-style tine (II).
void pianoCharacter (const std::string& dir)
{
    Score s;
    const double section = 9.0;
    for (int pass = 0; pass < 3; ++pass)
    {
        const double t0 = 0.4 + section * pass;
        s.pedal (t0 - 0.05, true);
        s.chord (t0, { 50, 57, 60, 64 }, 60, 3.0, 0.03);
        s.note (t0 + 0.5, 76, 70, 0.6);
        s.note (t0 + 1.0, 74, 55, 0.6);
        s.note (t0 + 1.5, 72, 85, 0.9);
        s.pedalChange (t0 + 3.0);
        s.chord (t0 + 3.0, { 45, 52, 59, 64, 67 }, 50, 3.0, 0.04);
        s.note (t0 + 3.6, 79, 110, 1.2); // a hard hit: listen for the bark on II
        s.note (t0 + 5.0, 71, 30, 1.5);  // a soft one: near-sine on II
        s.pedal (t0 + 7.5, false);
    }

    EngineParams p;
    p.windSpeedMs = 3.0f;
    p.windAir = 0.0f;
    p.rainLevel = 0.0f;
    p.rumbleMix = 0.2f;
    p.sustain = 1.2f;
    renderScore (dir + "/06_piano_I_to_II.wav", s, section * 3 + 1.0, p, [section] (double t, EngineParams& q) {
        q.character = (float) std::min (1.0, 0.5 * std::floor (t / section));
    });
}

// 7. Thunder is the strike: the same low phrase, near and far, with the crack (and the hammer's
//    re-contacts that go with it) off, at its default and at full - nothing else rolls the note.
void thunderStrike (const std::string& dir)
{
    Score s;
    const double section = 11.0;
    for (int pass = 0; pass < 3; ++pass)
    {
        const double t0 = 0.4 + section * pass;
        s.pedal (t0 - 0.05, true);
        s.note (t0, 21, 46, 3.2);                         // A0, distant
        s.note (t0 + 2.6, 28, 70, 3.0);                   // E1
        s.chord (t0 + 5.2, { 33, 40, 45, 52 }, 58, 4.6, 0.08); // A1 power chord, the upper notes untouched
        s.pedal (t0 + section - 0.6, false);
    }

    EngineParams p;
    p.windSpeedMs = 2.0f;
    p.windAir = 0.0f;
    p.rainLevel = 0.0f;
    p.sustain = 1.3f;
    renderScore (dir + "/07_thunder_strike.wav", s, section * 3 + 0.5, p, [section] (double t, EngineParams& q) {
        const int pass = std::min (2, (int) (t / section));
        q.crackLevel = pass == 0 ? 0.0f : (pass == 1 ? 0.3f : 1.0f);
    });
}

// 8. The storm follows the playing (storm_follow 1): a calm phrase (2 notes/s, V50) keeps the weather near its
//    settings (wind 8 m/s, rain 8 mm/h; activity A ~ 0.1), a run in D minor accelerating to 12 notes/s at V110 raises
//    it within a second or two (A ~ 0.4 at 8 s, 0.98 at 12 s: wind ~ 16 m/s, rain ~ 78 mm/h), and in the silence
//    after it the storm calms over several seconds (A ~ 0.6 at 16 s, where one soft chord barely stirs it; 0.1 at 22 s).
void stormFollowsPlaying (const std::string& dir)
{
    Score s;
    s.pedal (0.0, true);
    // 0-6 s: calm, two notes a second.
    const int calm[] = { 62, 65, 69, 67, 65, 64, 62, 64, 65, 69, 74, 69 };
    for (int i = 0; i < 12; ++i)
        s.note (0.25 + 0.5 * i, calm[i], 50, 0.9);
    s.note (0.25, 38, 46, 5.8);
    s.pedalChange (3.25);

    // 6-12 s: runs up and down D harmonic minor, 2 -> 12 notes/s, V60 -> V110, octaves on the strong beats.
    const int scale[] = { 50, 52, 53, 55, 57, 58, 61, 62, 64, 65, 67, 69, 70, 73, 74, 76, 77, 79, 81, 82, 85, 86 };
    const int n = (int) (sizeof (scale) / sizeof (scale[0]));
    s.pedalChange (6.0);
    double t = 6.0;
    int step = 0;
    while (t < 12.0)
    {
        const double u = (t - 6.0) / 6.0;                  // 0..1 across the run
        const double rate = 2.0 + 10.0 * std::min (1.0, u * 1.25);
        const int velocity = (int) std::lround (60.0 + 50.0 * std::min (1.0, u * 1.2));
        const int phase = step % (2 * (n - 1));
        const int key = scale[phase < n ? phase : 2 * (n - 1) - phase];
        s.note (t, key, velocity, 0.12);
        if (step % 4 == 0)
            s.note (t, key - 12, std::max (1, velocity - 8), 0.2);   // the octave below
        if (step % 24 == 23)
            s.pedalChange (t);
        t += 1.0 / rate;
        ++step;
    }
    s.chord (12.0, { 26, 38, 50, 62, 74 }, 112, 0.9, 0.0, 0);   // the run lands on Ds, ff
    s.pedal (13.2, false);

    // 12-22 s: silence, one soft chord at 16 s.
    s.pedal (15.9, true);
    s.chord (16.0, { 50, 57, 62, 65 }, 40, 3.0, 0.05, 3);
    s.pedal (19.5, false);

    EngineParams p;
    p.windSpeedMs = 8.0f;
    p.rainRateMMh = 8.0f;
    p.stormFollow = 1.0f;
    renderScore (dir + "/08_storm_follows_playing.wav", s, 22.0, p);
}

//==============================================================================
void calibrate (float character, int step)
{
    std::printf ("key  rms_dB(0.5s, >100Hz)\n");
    double sumDb = 0.0;
    int count = 0;
    for (int key = 21; key <= 108; key += std::max (step, 1))
    {
        PetrichorEngine e;
        e.prepare (kSampleRate, 256);
        EngineParams p;
        p.windSpeedMs = 0.0f; p.windAir = 0.0f; p.rainLevel = 0.0f; p.rumbleMix = 0.0f;
        p.character = character; p.resonance = 0.0f;
        p.crackLevel = 0.0f; p.airAbsorption = 0.0f; p.stereoWidth = 0.0f; p.masterDb = 0.0f;
        e.setParams (p);
        e.noteOn (key, 80);

        const size_t n = kSampleRate / 2;
        std::vector<float> l (n), r (n);
        for (size_t pos = 0; pos < n; pos += 64)
            e.process (l.data() + pos, r.data() + pos, (int) std::min<size_t> (64, n - pos));

        // Crude loudness: 2nd-order high-pass at 100 Hz, then RMS.
        OnePoleHP h1, h2;
        h1.setCutoff (100.0f, kSampleRate);
        h2.setCutoff (100.0f, kSampleRate);
        double sum = 0.0;
        for (size_t i = 0; i < n; ++i)
        {
            const float y = h2.process (h1.process (0.5f * (l[i] + r[i])));
            sum += (double) y * y;
        }
        const double db = 10.0 * std::log10 (sum / (double) n + 1e-20);
        sumDb += db;
        ++count;
        std::printf ("%3d  %6.1f\n", key, db);
    }
    // The mean of the printed keys: Piano I's calibration target is -32 +- 0.5 dB over all 88 keys (step 1).
    std::printf ("mean %6.2f dB over %d keys\n", sumDb / (double) std::max (count, 1), count);
}

} // namespace

/** PETRICHOR_BODY / PETRICHOR_STRIKE = off: Piano I without its body bank / strike modes (see the top). */
void applyClassSwitches (PetrichorEngine& e)
{
    auto off = [] (const char* name) { const char* v = std::getenv (name); return v != nullptr && std::string (v) == "off"; };
    e.setModelClasses (! off ("PETRICHOR_BODY"), ! off ("PETRICHOR_STRIKE"));
    e.setModelNoises (! off ("PETRICHOR_RELEASE"), ! off ("PETRICHOR_PEDAL"));
    e.setReleaseResonance (! off ("PETRICHOR_HARM"), ! off ("PETRICHOR_DAMPBANK"));
}

/** Piano I's release noise of one key (table >= 0: a PEDL table instead) through PianoBody alone, at gain 1. */
int renderBodyNoise (int key, int table, double seconds, const std::string& path, float gain)
{
    PianoBody body;
    body.prepare (kSampleRate);
    body.setStereoWidth (EngineParams{}.stereoWidth);
    if (table >= 0)
        body.pedal (table, gain);
    else
    {
        BodyRelease r;
        r.valid = true;
        r.key = key;
        r.gain = gain;
        body.release (r);
    }
    const size_t n = (size_t) (seconds * kSampleRate);
    std::vector<float> left (n), right (n);
    for (size_t pos = 0; pos < n; pos += 32)
    {
        const int chunk = (int) std::min<size_t> (32, n - pos);
        body.render (left.data() + pos, right.data() + pos, chunk);
        body.controlTick();
    }
    return tools::writeWav24 (path, left, right, kSampleRate) ? 0 : 1;
}

// One bare note for measurement against the recordings (Tools/hybrid/compare_to_recordings.py):
// no weather, no crack, no air absorption; the stereo width as given (the factory default: Piano I's
// recorded image); sympathetic strings off unless asked for.
int renderBareNote (int key, int velocity, double seconds, float character, float resonance, float width,
                    bool settled, float masterDb, const std::string& path)
{
    PetrichorEngine e;
    EngineParams p;
    p.windSpeedMs = 0.0f; p.windAir = 0.0f; p.rainLevel = 0.0f; p.rumbleMix = 0.0f;
    p.crackLevel = 0.0f; p.airAbsorption = 0.0f; p.resonance = resonance; p.stereoWidth = width;
    p.masterDb = masterDb; p.character = character;
    if (settled)
        e.setParams (p); // prepare() then starts its smoothed gains at these settings
    e.prepare (kSampleRate, 256);
    e.setParams (p);
    applyClassSwitches (e);
    const size_t n = (size_t) (seconds * kSampleRate);
    std::vector<float> left (n), right (n);
    // The file starts with kBareNotePreroll seconds of digital silence before the engine's output, so it holds
    // silence before the onset, as a recording does: compare_to_recordings.py trims both files to 3 ms before
    // their onset and cannot when the sound starts at sample 0 (the synthesis then sits up to 3 ms late against
    // the recording). The engine itself is not run during the lead-in: its output is the same as without it.
    const size_t onAt = std::min (n, (size_t) std::lround (kBareNotePreroll * kSampleRate));
    e.noteOn (key, velocity);
    for (size_t pos = onAt; pos < n; pos += 64)
        e.process (left.data() + pos, right.data() + pos, (int) std::min<size_t> (64, n - pos));
    return tools::writeWav24 (path, left, right, kSampleRate) ? 0 : 1;
}

// A short passage with the bare settings of renderBareNote. Events are applied at their exact sample
// (process() is split at each event time), note-offs before note-ons that land on the same sample.
int renderBareEvents (const std::string& eventsPath, double seconds, float character, const std::string& path,
                      bool settled = false, float masterDb = 0.0f, float width = EngineParams{}.stereoWidth)
{
    struct Ev { long long sample; int order; int key, velocity; };   // order: 0 off, 1 on, 2 pedal (key 1 down, 0 up)
    std::vector<Ev> evs;
    FILE* f = std::fopen (eventsPath.c_str(), "r");
    if (f == nullptr) { std::fprintf (stderr, "cannot open %s\n", eventsPath.c_str()); return 1; }
    char line[512];
    while (std::fgets (line, sizeof line, f) != nullptr)
    {
        double t = 0, dur = 0; int key = 0, vel = 0;
        if (std::sscanf (line, "pedal %lf %d", &t, &key) == 2)
        {
            evs.push_back ({ std::llround (t * kSampleRate), 2, key != 0 ? 1 : 0, 0 });
            continue;
        }
        if (line[0] == '#' || std::sscanf (line, "%lf %d %d %lf", &t, &key, &vel, &dur) != 4) continue;
        evs.push_back ({ std::llround (t * kSampleRate), 1, key, vel });
        evs.push_back ({ std::llround ((t + dur) * kSampleRate), 0, key, 0 });
    }
    std::fclose (f);
    std::stable_sort (evs.begin(), evs.end(), [] (const Ev& a, const Ev& b) { return a.sample != b.sample ? a.sample < b.sample : a.order < b.order; });

    PetrichorEngine e;
    EngineParams p;
    p.windSpeedMs = 0.0f; p.windAir = 0.0f; p.rainLevel = 0.0f; p.rumbleMix = 0.0f;
    p.crackLevel = 0.0f; p.airAbsorption = 0.0f; p.resonance = 0.0f;
    p.masterDb = masterDb; p.character = character; p.stereoWidth = width;
    if (settled)
        e.setParams (p); // prepare() then starts its smoothed gains at these settings
    e.prepare (kSampleRate, 256);
    e.setParams (p);
    applyClassSwitches (e);

    const size_t n = (size_t) (seconds * kSampleRate);
    std::vector<float> left (n), right (n);
    size_t pos = 0, next = 0;
    while (pos < n)
    {
        while (next < evs.size() && evs[next].sample <= (long long) pos)
        {
            if (evs[next].order == 2)      e.setSustainPedal (evs[next].key != 0);
            else if (evs[next].order == 1) e.noteOn (evs[next].key, evs[next].velocity);
            else                           e.noteOff (evs[next].key);
            ++next;
        }
        size_t chunk = std::min<size_t> (64, n - pos);
        if (next < evs.size()) chunk = std::min<size_t> (chunk, (size_t) std::max<long long> (1, evs[next].sample - (long long) pos));
        e.process (left.data() + pos, right.data() + pos, (int) chunk);
        pos += chunk;
    }
    return tools::writeWav24 (path, left, right, kSampleRate) ? 0 : 1;
}

int main (int argc, char** argv)
{
    const std::string arg = argc > 1 ? argv[1] : ".";
    if (arg == "--note" && argc >= 6)
        return renderBareNote (std::atoi (argv[2]), std::atoi (argv[3]), std::atof (argv[4]),
                               argc > 6 ? (float) std::atof (argv[6]) : 0.0f,
                               argc > 7 ? (float) std::atof (argv[7]) : 0.0f,
                               argc > 8 ? (float) std::atof (argv[8]) : EngineParams{}.stereoWidth,
                               argc > 9 && std::atoi (argv[9]) != 0,
                               argc > 10 ? (float) std::atof (argv[10]) : 0.0f, argv[5]);
    if (arg == "--model-gain")
    {
        std::printf ("%.6f\n", (double) PianoVoice::modelGainDb());
        return 0;
    }
    if (arg == "--body-release" && argc >= 5)
        return renderBodyNoise (std::atoi (argv[2]), -1, std::atof (argv[3]), argv[4], argc > 5 ? (float) std::atof (argv[5]) : 1.0f);
    if (arg == "--body-pedal" && argc >= 5)
        return renderBodyNoise (0, std::atoi (argv[2]), std::atof (argv[3]), argv[4], argc > 5 ? (float) std::atof (argv[5]) : 1.0f);
    if (arg == "--events" && argc >= 5)
        return renderBareEvents (argv[2], std::atof (argv[3]), argc > 5 ? (float) std::atof (argv[5]) : 0.0f, argv[4],
                                 argc > 6, argc > 6 ? (float) std::atof (argv[6]) : 0.0f,
                                 argc > 7 ? (float) std::atof (argv[7]) : EngineParams{}.stereoWidth);
    if (arg == "--calibrate")
    {
        calibrate (argc > 2 ? (float) std::atof (argv[2]) : 0.0f, argc > 3 ? std::atoi (argv[3]) : 3);
        return 0;
    }

    velocityIsDistance (arg);
    windOverlayToFuse (arg);
    rainOverlayToFuse (arg);
    stormPrelude (arg);
    dryPiano (arg);
    pianoCharacter (arg);
    thunderStrike (arg);
    stormFollowsPlaying (arg);
    return 0;
}
