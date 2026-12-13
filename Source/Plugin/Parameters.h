#pragma once

// PETRICHOR_SPECS_ONLY: just the parameter table, without JUCE (used by the browser build in Tools/web).
#if ! defined (PETRICHOR_SPECS_ONLY)
 #include <JuceHeader.h>
#endif
#include <array>
#include <string_view>
#include "PetrichorEngine.h"

namespace petrichor::params
{

/** One automatable control. The frontend binds to `id` through a WebSliderRelay of the same name. */
struct Spec
{
    const char* id;
    const char* name;
    const char* unit;
    float min, max, defaultValue;
    float centre; // value shown at the knob's midpoint (skew); <= min (e.g. -100) means linear
    float EngineParams::* field;
};

// Keep in sync with frontend/src/params.js (ids, ranges and defaults).
inline const std::array<Spec, 28>& all()
{
    static const std::array<Spec, 28> specs { {
        // Piano
        { "hammer_hardness", "Hammer Hardness", "",     0.0f,    1.0f,    0.5f,   0.0f,   &EngineParams::hammerHardness },
        { "sustain",         "Sustain",         "x",    0.3f,    3.0f,    1.0f,   1.0f,   &EngineParams::sustain },
        { "unison",          "String Detune",   "ct",   0.0f,    4.0f,    1.2f,   0.0f,   &EngineParams::unisonCents },
        { "stereo_width",    "Stereo Width",    "",     0.0f,    1.0f,    0.7f,   0.0f,   &EngineParams::stereoWidth },
        { "piano_level",     "Piano Level",     "dB",  -24.0f,   6.0f,    0.0f, -100.0f,   &EngineParams::pianoLevelDb },
        { "piano_character", "Piano I/II",      "",      0.0f,    1.0f,    0.0f,   0.0f,   &EngineParams::character },
        { "resonance",       "String Resonance", "",     0.0f,    1.0f,    0.5f,   0.0f,   &EngineParams::resonance },
        { "tuning",          "Tuning A4",       "Hz",  415.0f, 466.0f,  440.0f,   0.0f,   &EngineParams::tuningA4Hz },

        // Thunder: the hammer-string interaction (always fused)
        { "storm_distance",  "Storm Distance",  "m",    50.0f, 4000.0f, 600.0f,  800.0f, &EngineParams::stormDistanceM },
        { "crack_level",     "Crack",           "",      0.0f,    1.0f,    0.3f,   0.0f,   &EngineParams::crackLevel },
        { "air_absorption",  "Air Absorption",  "",      0.0f,    1.0f,    0.35f,  0.0f,   &EngineParams::airAbsorption },
        { "rumble_mix",      "Rumble",          "",      0.0f,    1.0f,    0.5f,   0.0f,   &EngineParams::rumbleMix },
        { "rumble_decay",    "Rumble Decay",    "s",     0.5f,   12.0f,    3.5f,   4.0f,   &EngineParams::rumbleDecayS },

        // Wind
        { "wind_speed",      "Wind Speed",      "m/s",   0.0f,   30.0f,    8.0f,   8.0f,   &EngineParams::windSpeedMs },
        { "turbulence",      "Turbulence",      "",      0.0f,    1.0f,    0.35f,  0.0f,   &EngineParams::turbulence },
        { "gust_length",     "Gust Length",     "m",     2.0f,  100.0f,   12.0f,  15.0f,   &EngineParams::gustLengthM },
        { "wind_blend",      "Wind Overlay/Fuse", "",    0.0f,    1.0f,    0.7f,   0.0f,   &EngineParams::windBlend },
        { "wind_pitch",      "Wind Pitch",      "",      0.0f,    1.0f,    0.35f,  0.0f,   &EngineParams::windPitch },
        { "wind_timbre",     "Wind Timbre",     "",      0.0f,    1.0f,    0.4f,   0.0f,   &EngineParams::windTimbre },
        { "wind_air",        "Air Level",       "",      0.0f,    1.0f,    0.3f,   0.0f,   &EngineParams::windAir },

        // Rain
        { "rain_rate",       "Rain Rate",       "mm/h",  0.0f,  150.0f,    8.0f,  15.0f,   &EngineParams::rainRateMMh },
        { "rain_coupling",   "Wind Coupling",   "",      0.0f,    1.0f,    0.6f,   0.0f,   &EngineParams::rainCoupling },
        { "rain_level",      "Rain Level",      "",      0.0f,    1.0f,    0.35f,  0.0f,   &EngineParams::rainLevel },
        { "rain_surface",    "Puddles",         "",      0.0f,    1.0f,    0.3f,   0.0f,   &EngineParams::rainSurface },
        { "rain_blend",      "Rain Overlay/Fuse", "",    0.0f,    1.0f,    0.5f,   0.0f,   &EngineParams::rainBlend },
        { "rain_follow",     "Piano Follow",    "",      0.0f,    1.0f,    0.6f,   0.0f,   &EngineParams::rainFollow },

        // Master
        { "master",          "Master",          "dB",  -24.0f,   6.0f,   -2.0f, -100.0f,   &EngineParams::masterDb },

        // Storm (appended in state v2, so the earlier parameters keep their index)
        { "storm_follow",    "Storm Follow",    "",      0.0f,    1.0f,    0.5f,   0.0f,   &EngineParams::stormFollow },
    } };
    return specs;
}

/** A parameter added after state version 0: a saved state older than `sinceVersion` loads it as `before` (the
    value that reproduces how that state sounded), not as its default. */
struct LegacyValue
{
    const char* id;
    int sinceVersion;
    float before;
};
inline constexpr LegacyValue kLegacyValues[] = {
    { "storm_follow", 2, 0.0f },   // before v2 the storm did not follow the playing
};

/** The version hint of a parameter's `ParameterID`. JUCE sorts Audio Unit parameters by version hint, then by a hash of
    the id (juce_AudioProcessorParameter.h), so a parameter added with hint 1 would land among the original 27 and shift
    their indices in Logic and GarageBand. The original 27 keep hint 1; a later one takes the state version it arrived in
    (kLegacyValues[].sinceVersion), which sorts it after them. The one place that decides it. */
inline int versionHintFor (std::string_view id)
{
    for (const auto& legacy : kLegacyValues)
        if (id == legacy.id)
            return legacy.sinceVersion;
    return 1;
}

#if ! defined (PETRICHOR_SPECS_ONLY)
inline juce::NormalisableRange<float> rangeFor (const Spec& s)
{
    juce::NormalisableRange<float> range (s.min, s.max);
    if (s.centre > s.min && s.centre < s.max)
        range.setSkewForCentre (s.centre);
    return range;
}

inline juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    for (const auto& s : all())
    {
        const juce::String unit (s.unit);
        auto toText = [unit, s] (float v, int)
        {
            if (unit.isEmpty())
                return juce::String (juce::roundToInt (v * 100.0f)) + " %";
            const float width = s.max - s.min;
            const int decimals = width <= 5.0f ? 2 : (width <= 100.0f ? 1 : 0);
            const auto number = decimals == 0 ? juce::String (juce::roundToInt (v)) : juce::String (v, decimals);
            return number + " " + unit;
        };
        auto fromText = [unit] (const juce::String& text)
        {
            const float v = text.trim().getFloatValue(); // keeps sign and exponent, stops at the unit
            return unit.isEmpty() ? v / 100.0f : v;
        };

        layout.add (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID { s.id, versionHintFor (s.id) }, s.name, rangeFor (s), s.defaultValue,
            juce::AudioParameterFloatAttributes().withLabel (unit)
                                                 .withStringFromValueFunction (toText)
                                                 .withValueFromStringFunction (fromText)));
    }
    return layout;
}
#endif

} // namespace petrichor::params
