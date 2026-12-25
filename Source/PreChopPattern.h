#pragma once

#include "Params.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <cmath>

namespace gv
{
/** What the user dialled in, already converted to seconds / linear units. Plain data, safe to copy anywhere. */
struct PreChopSettings
{
    float  sensitivity  = 0.5f;     // 0..1
    float  thresholdDb  = -32.0f;
    double chopSeconds  = 0.1;
    int    repetitions  = 4;
    double stepSeconds  = 0.125;    // distance between two chops (RATE)
    double preRollSteps = 0.0;      // 0 = AUTO
    float  mix          = 1.0f;     // linear, relative to the original vocal

    static double stepFromTempo (int rateIndex, double bpm) noexcept
    {
        if (! (std::isfinite (bpm) && bpm > 1.0 && bpm < 999.0)) bpm = kFallbackBpm;
        return kRates[juce::jlimit (0, kNumRates - 1, rateIndex)].beats * 60.0 / bpm;
    }
};

/** Timing of one sequence, in samples and relative to the vocal onset. The single source of truth for the
    real-time engine, the offline render and the timeline drawn in the editor.

        chop k starts `offset (k)` samples BEFORE the vocal:   preRoll - k * step                                  */
struct PreChopPattern
{
    static constexpr int maxChops = 16;

    int count = 0;       // REPETITIONS
    int step = 1;
    int preRoll = 0;
    int length = 0;      // audible length of one chop: never longer than a step, so chops don't pile up

    static PreChopPattern make (const PreChopSettings& s, double sampleRate) noexcept
    {
        auto safe = [] (double v, double lo, double hi, double fallback) { return std::isfinite (v) ? juce::jlimit (lo, hi, v) : fallback; };
        PreChopPattern p;
        p.count = juce::jlimit (1, maxChops, s.repetitions);
        p.step = juce::jmax (1, (int) std::llround (safe (s.stepSeconds, 0.005, 60.0, 0.125) * sampleRate));
        const double steps = safe (s.preRollSteps, 0.0, 64.0, 0.0);
        p.preRoll = (int) std::llround ((steps < 0.25 ? (double) p.count : steps) * (double) p.step);
        p.length = juce::jmin (p.step, juce::jmax (1, (int) std::llround (safe (s.chopSeconds, 0.005, 2.0, 0.1) * sampleRate)));
        return p;
    }

    int offset (int k) const noexcept                      { return preRoll - k * step; }
    /** A chop plays when it starts before the vocal and the lookahead reaches far enough back. */
    bool plays (int k, int maxOffset) const noexcept       { return offset (k) > 0 && offset (k) <= maxOffset; }
    /** Audible length of chop k: the original vocal always cuts the last one. */
    int lengthOf (int k) const noexcept                    { return juce::jmin (length, offset (k)); }

    int numPlaying (int maxOffset) const noexcept
    {
        int n = 0;
        for (int k = 0; k < count; ++k) n += plays (k, maxOffset) ? 1 : 0;
        return n;
    }

    /** Click-free window of a chop of n samples: 1.5 ms in, up to 12 ms out (raised cosine). */
    static float window (int i, int n, double sampleRate) noexcept
    {
        const int in  = juce::jmin (n / 4, (int) (0.0015 * sampleRate));
        const int out = juce::jmin (n / 2, (int) (0.012 * sampleRate));
        float g = 1.0f;
        if (i < in)       g *= 0.5f - 0.5f * std::cos (juce::MathConstants<float>::pi * ((float) i + 0.5f) / (float) in);
        if (i >= n - out) g *= 0.5f - 0.5f * std::cos (juce::MathConstants<float>::pi * ((float) (n - i) - 0.5f) / (float) out);
        return g;
    }
};

/** Offline version: adds the chops of `vocal` (sample 0 = the attack) to `dest`, whose END is the attack. */
inline void addChopsBeforeEnd (juce::AudioBuffer<float>& dest, const juce::AudioBuffer<float>& vocal,
                               const PreChopSettings& s, double sampleRate)
{
    const auto p = PreChopPattern::make (s, sampleRate);
    const int total = dest.getNumSamples();
    if (vocal.getNumChannels() <= 0) return;

    for (int k = 0; k < p.count; ++k)
    {
        if (! p.plays (k, total)) continue;               // would start before the file does
        const int n = p.lengthOf (k), start = total - p.offset (k);
        for (int ch = 0; ch < dest.getNumChannels(); ++ch)
        {
            const float* src = vocal.getReadPointer (juce::jmin (ch, vocal.getNumChannels() - 1));
            float* dst = dest.getWritePointer (ch);
            for (int i = 0; i < juce::jmin (n, vocal.getNumSamples()); ++i)
                dst[start + i] += src[i] * s.mix * PreChopPattern::window (i, n, sampleRate);
        }
    }
}
} // namespace gv
