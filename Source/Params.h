#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <cmath>

namespace gv
{
namespace ids
{
    inline constexpr const char* length = "length";
    inline constexpr const char* size   = "size";
    inline constexpr const char* tone   = "tone";
    inline constexpr const char* width  = "width";
    inline constexpr const char* output = "output";

    // ---- added in 2.0 (never rename or remove: these strings identify the parameters inside saved sessions) ----
    inline constexpr const char* lowCut      = "lowcut";
    inline constexpr const char* bypass      = "gvbypass";      // in-plugin PROCESSED / ORIGINAL comparison
    inline constexpr const char* pcOn        = "pc_on";
    inline constexpr const char* pcSens      = "pc_sens";
    inline constexpr const char* pcThreshold = "pc_threshold";
    inline constexpr const char* pcLength    = "pc_length";     // ms
    inline constexpr const char* pcReps      = "pc_reps";
    inline constexpr const char* pcSync      = "pc_sync";
    inline constexpr const char* pcRate      = "pc_rate";       // musical subdivision (SYNC on)
    inline constexpr const char* pcRateMs    = "pc_rate_ms";    // free interval (SYNC off)
    inline constexpr const char* pcPreRoll   = "pc_preroll";    // in RATE steps, 0 = AUTO (= REPETITIONS)
    inline constexpr const char* pcMix       = "pc_mix";
    inline constexpr const char* pcLookahead = "pc_lookahead";
    inline constexpr const char* pcPrint     = "pc_print";      // also render the chops into the generated WAV
}

constexpr double kFallbackBpm = 120.0;
constexpr int    kFallbackNumerator = 4;
constexpr int    kFallbackDenominator = 4;

/** LENGTH choice index -> fraction of a bar (0 = 1/4, 1 = 1/2, 2 = 1 bar). */
inline double lengthInBars (int index) noexcept
{
    return index <= 0 ? 0.25 : (index == 1 ? 0.5 : 1.0);
}

/** Duration of one bar in seconds. Invalid tempo / time signature fall back to 120 BPM, 4/4. */
inline double barDurationSeconds (double bpm, int numerator, int denominator) noexcept
{
    if (! (std::isfinite (bpm) && bpm > 1.0 && bpm < 999.0)) bpm = kFallbackBpm;
    if (numerator <= 0)   numerator = kFallbackNumerator;
    if (denominator <= 0) denominator = kFallbackDenominator;
    return (double) numerator * (4.0 / (double) denominator) * 60.0 / bpm;
}

/** Exact length of the generated swell in samples for the chosen musical LENGTH. */
inline int lengthInSamples (int lengthIndex, double bpm, int numerator, int denominator, double sampleRate) noexcept
{
    return (int) std::llround (lengthInBars (lengthIndex) * barDurationSeconds (bpm, numerator, denominator) * sampleRate);
}

/** LOW CUT: anything at or below this frequency means "off" (the render is then identical to version 1). */
constexpr float kLowCutOffHz = 20.0f;

/** RATE subdivisions, slow to fast. The order is part of the session format. */
struct RateDivision { const char* name; double beats; };
inline constexpr RateDivision kRates[] = {
    { "1/4", 1.0 },         { "1/8.", 0.75 },        { "1/4T", 2.0 / 3.0 }, { "1/8", 0.5 },   { "1/16.", 0.375 },
    { "1/8T", 1.0 / 3.0 },  { "1/16", 0.25 },        { "1/16T", 1.0 / 6.0 }, { "1/32", 0.125 }, { "1/32T", 1.0 / 12.0 },
    { "1/64", 0.0625 } };
constexpr int kNumRates = (int) (sizeof (kRates) / sizeof (kRates[0]));

/** LOOKAHEAD choices: the longest PRE-ROLL that fits (= the latency reported to the host, plus the analysis time). */
inline constexpr double kLookaheadSeconds[] = { 0.5, 1.0, 2.0, 4.0 };
constexpr int kNumLookaheads = 4;
constexpr double kMaxLookaheadSeconds = 4.0;

inline juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout layout;

    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { ids::length, 1 }, "Length",
                                                         StringArray { "1/4 BAR", "1/2 BAR", "1 BAR" }, 1));

    const auto number = [] (const String& t) { return t.retainCharacters ("0123456789.-").getFloatValue(); };

    auto percent = AudioParameterFloatAttributes()
        .withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v * 100.0f)) + " %"; })
        .withValueFromStringFunction ([number] (const String& t) { return number (t) * 0.01f; });     // "65 %" typed in the host or the editor

    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { ids::size, 1 }, "Size",
                                                        NormalisableRange<float> (0.0f, 1.0f, 0.001f), 0.5f, percent));
    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { ids::tone, 1 }, "Tone",
                                                        NormalisableRange<float> (0.0f, 1.0f, 0.001f), 0.5f, percent));
    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { ids::width, 1 }, "Width",
                                                        NormalisableRange<float> (0.0f, 2.0f, 0.01f), 1.0f, percent));

    auto db = AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int)
    {
        return String (v, 1) + " dB";
    }).withValueFromStringFunction (number);
    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { ids::output, 1 }, "Output",
                                                        NormalisableRange<float> (-24.0f, 12.0f, 0.1f), 0.0f, db));

    // ------------------------------------------------------------------ 2.0
    const auto ms = AudioParameterFloatAttributes()
        .withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)) + " ms"; })
        .withValueFromStringFunction (number);

    NormalisableRange<float> cutRange (kLowCutOffHz, 800.0f, 1.0f);
    cutRange.setSkewForCentre (160.0f);
    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { ids::lowCut, 2 }, "Low Cut", cutRange, kLowCutOffHz,
        AudioParameterFloatAttributes()
            .withStringFromValueFunction ([] (float v, int) { return v <= kLowCutOffHz + 0.5f ? String ("OFF") : String (roundToInt (v)) + " Hz"; })
            .withValueFromStringFunction ([number] (const String& t)
                { return t.containsIgnoreCase ("off") ? kLowCutOffHz : number (t) * (t.containsIgnoreCase ("k") ? 1000.0f : 1.0f); })));

    layout.add (std::make_unique<AudioParameterBool> (ParameterID { ids::bypass, 2 }, "Compare Original", false));
    layout.add (std::make_unique<AudioParameterBool> (ParameterID { ids::pcOn, 2 }, "Pre-Chop", false));
    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { ids::pcSens, 2 }, "Chop Sensitivity",
                                                        NormalisableRange<float> (0.0f, 1.0f, 0.001f), 0.5f, percent));
    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { ids::pcThreshold, 2 }, "Chop Threshold",
                                                        NormalisableRange<float> (-60.0f, 0.0f, 0.1f), -32.0f,
        AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int) { return String (v, 1) + " dB"; })
                                       .withValueFromStringFunction (number)));

    NormalisableRange<float> lenRange (15.0f, 500.0f, 1.0f);
    lenRange.setSkewForCentre (110.0f);
    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { ids::pcLength, 2 }, "Chop Length", lenRange, 100.0f, ms));
    layout.add (std::make_unique<AudioParameterInt> (ParameterID { ids::pcReps, 2 }, "Chop Repetitions", 1, 16, 4));
    layout.add (std::make_unique<AudioParameterBool> (ParameterID { ids::pcSync, 2 }, "Chop Sync", true));

    StringArray rateNames;
    for (const auto& r : kRates) rateNames.add (r.name);
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { ids::pcRate, 2 }, "Chop Rate", rateNames, 6));

    NormalisableRange<float> rateRange (20.0f, 1000.0f, 1.0f);
    rateRange.setSkewForCentre (150.0f);
    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { ids::pcRateMs, 2 }, "Chop Rate Free", rateRange, 125.0f, ms));

    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { ids::pcPreRoll, 2 }, "Chop Pre-Roll",
                                                        NormalisableRange<float> (0.0f, 16.0f, 0.5f), 0.0f,
        AudioParameterFloatAttributes()
            .withStringFromValueFunction ([] (float v, int)
                { return v < 0.25f ? String ("AUTO") : String (v, std::abs (v - std::round (v)) < 0.01f ? 0 : 1) + (v == 1.0f ? " step" : " steps"); })
            .withValueFromStringFunction ([number] (const String& t) { return t.containsIgnoreCase ("auto") ? 0.0f : number (t); })));

    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { ids::pcMix, 2 }, "Chop Mix",
                                                        NormalisableRange<float> (0.0f, 1.5f, 0.01f), 1.0f, percent));
    // Changes the plugin latency, so hosts must not automate it.
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { ids::pcLookahead, 2 }, "Chop Lookahead",
                                                         StringArray { "0.5 s", "1 s", "2 s", "4 s" }, 1,
                                                         AudioParameterChoiceAttributes().withAutomatable (false)));
    layout.add (std::make_unique<AudioParameterBool> (ParameterID { ids::pcPrint, 2 }, "Chops In WAV", false));
    return layout;
}
} // namespace gv
