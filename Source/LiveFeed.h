#pragma once

#include "PreChopPattern.h"
#include <array>
#include <atomic>
#include <cstdint>

namespace gv
{
/** One-way, lock-free window from the audio thread to the editor.
    The audio thread only ever stores into fixed-size atomics; the editor polls them at its own frame rate. */
class LiveFeed
{
public:
    static constexpr int numBins = 16384;                 // 1 ms each: 16 s of history
    static constexpr int numTriggers = 32;

    struct Trigger
    {
        std::int64_t onset = 0;                           // absolute input sample of the vocal onset
        PreChopPattern pattern;
        int maxOffset = 0;                                // lookahead available for it
    };

    void prepare (double sampleRate) noexcept
    {
        const int spb = juce::jmax (1, (int) std::lround (sampleRate * 0.001));
        samplesPerBin.store (spb);
        for (auto& b : bins) b.store (0.0f, std::memory_order_relaxed);
        binPeak = 0.0f; binFill = 0;
        binsWritten.store (0); triggersWritten.store (0); outputPosition.store (0);
    }

    //==== audio thread
    void pushSample (float absValue) noexcept
    {
        binPeak = juce::jmax (binPeak, absValue);
        if (++binFill < samplesPerBin.load (std::memory_order_relaxed)) return;
        const auto w = binsWritten.load (std::memory_order_relaxed);
        bins[(size_t) (w % numBins)].store (binPeak, std::memory_order_relaxed);
        binsWritten.store (w + 1, std::memory_order_release);
        binPeak = 0.0f; binFill = 0;
    }

    void pushTrigger (const Trigger& t) noexcept
    {
        const auto w = triggersWritten.load (std::memory_order_relaxed);
        auto& s = slots[(size_t) (w % numTriggers)];
        s.onset.store (t.onset, std::memory_order_relaxed);
        s.count.store (t.pattern.count, std::memory_order_relaxed);
        s.step.store (t.pattern.step, std::memory_order_relaxed);
        s.preRoll.store (t.pattern.preRoll, std::memory_order_relaxed);
        s.length.store (t.pattern.length, std::memory_order_relaxed);
        s.maxOffset.store (t.maxOffset, std::memory_order_relaxed);
        triggersWritten.store (w + 1, std::memory_order_release);
    }

    void setOutputPosition (std::int64_t p) noexcept      { outputPosition.store (p, std::memory_order_relaxed); }

    //==== editor
    int getSamplesPerBin() const noexcept                 { return samplesPerBin.load (std::memory_order_relaxed); }
    std::int64_t getBinsWritten() const noexcept          { return binsWritten.load (std::memory_order_acquire); }
    std::int64_t getTriggersWritten() const noexcept      { return triggersWritten.load (std::memory_order_acquire); }
    /** Input-time position of what is leaving the plugin right now. */
    std::int64_t getOutputPosition() const noexcept       { return outputPosition.load (std::memory_order_relaxed); }

    float getBin (std::int64_t index) const noexcept
    {
        const auto w = getBinsWritten();
        if (index < 0 || index >= w || index < w - numBins + 64) return 0.0f;
        return bins[(size_t) (index % numBins)].load (std::memory_order_relaxed);
    }

    Trigger getTrigger (std::int64_t index) const noexcept
    {
        const auto& s = slots[(size_t) (index % numTriggers)];
        Trigger t;
        t.onset = s.onset.load (std::memory_order_relaxed);
        t.pattern.count = s.count.load (std::memory_order_relaxed);
        t.pattern.step = juce::jmax (1, s.step.load (std::memory_order_relaxed));
        t.pattern.preRoll = s.preRoll.load (std::memory_order_relaxed);
        t.pattern.length = s.length.load (std::memory_order_relaxed);
        t.maxOffset = s.maxOffset.load (std::memory_order_relaxed);
        return t;
    }

private:
    struct Slot { std::atomic<std::int64_t> onset { 0 }; std::atomic<int> count { 0 }, step { 1 }, preRoll { 0 }, length { 0 }, maxOffset { 0 }; };

    std::atomic<int> samplesPerBin { 48 };
    std::array<std::atomic<float>, numBins> bins {};
    std::array<Slot, numTriggers> slots;
    std::atomic<std::int64_t> binsWritten { 0 }, triggersWritten { 0 }, outputPosition { 0 };
    float binPeak = 0.0f;                                 // audio thread only
    int binFill = 0;
};
} // namespace gv
