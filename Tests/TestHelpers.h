#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <cmath>
#include <vector>

/** Defined in Tests.cpp: counts operator new calls made by the current thread while tracking is on. */
void startAllocationTracking();
int stopAllocationTracking();

namespace testvoice
{
/** Something that behaves like a sung word: optional consonant (noise), then a voiced part with harmonics. */
struct Word { double at; double seconds; float level; double consonant = 0.02; double attack = 0.008; double pitch = 170.0; };

inline juce::AudioBuffer<float> render (double sr, double seconds, const std::vector<Word>& words, float noiseFloor = 0.0f, int channels = 2)
{
    juce::AudioBuffer<float> b (channels, (int) (seconds * sr));
    juce::Random r (42);
    for (int i = 0; i < b.getNumSamples(); ++i)
    {
        const double t = (double) i / sr;
        double v = noiseFloor * (r.nextDouble() * 2.0 - 1.0);
        for (const auto& w : words)
        {
            const double x = t - w.at;
            if (x < 0.0 || x > w.seconds) continue;
            const double end = juce::jmin (1.0, (w.seconds - x) / 0.05);
            if (x < w.consonant) v += 0.35 * w.level * (r.nextDouble() * 2.0 - 1.0) * juce::jmin (1.0, x / 0.002);
            const double y = x - w.consonant;
            if (y > 0.0)
            {
                double s = 0.0;
                for (int h = 1; h <= 8; ++h) s += std::sin (juce::MathConstants<double>::twoPi * w.pitch * h * y + h * h) / h;
                v += 0.45 * w.level * s * (1.0 - std::exp (-y / w.attack)) * end * (0.7 + 0.3 * std::exp (-y * 3.0));
            }
        }
        for (int c = 0; c < channels; ++c) b.setSample (c, i, (float) (c == 0 ? v : v * 0.8));
    }
    return b;
}
}
