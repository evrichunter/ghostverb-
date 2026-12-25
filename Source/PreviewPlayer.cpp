#include "PreviewPlayer.h"

namespace gv
{
void PreviewPlayer::prepare (double sr) noexcept
{
    fadeStep = (float) (1.0 / juce::jmax (8.0, 0.002 * sr));
}

void PreviewPlayer::play (std::shared_ptr<const juce::AudioBuffer<float>> audio)
{
    std::shared_ptr<const juce::AudioBuffer<float>> old;
    {
        juce::SpinLock::ScopedLockType sl (lock);
        old = std::move (held);
        held = std::move (audio);
        raw = held.get();
        pos = 0;
        gain = 0.0f;
        restarted = true;
        stopRequested.store (false);
        totalAtomic.store (raw != nullptr ? raw->getNumSamples() : 0);
        posAtomic.store (0);
        playing.store (raw != nullptr && raw->getNumSamples() > 0, std::memory_order_release);
    }
}   // `old` is released here, outside the lock and away from the audio thread

void PreviewPlayer::stop() noexcept
{
    stopRequested.store (true);
}

float PreviewPlayer::getPosition() const noexcept
{
    const int total = totalAtomic.load();
    return total > 0 ? (float) posAtomic.load() / (float) total : 0.0f;
}

void PreviewPlayer::mixInto (juce::AudioBuffer<float>& out) noexcept
{
    if (! playing.load (std::memory_order_acquire)) return;

    juce::SpinLock::ScopedTryLockType sl (lock);
    if (! sl.isLocked() || raw == nullptr || out.getNumChannels() <= 0) return;

    const int total = raw->getNumSamples();
    const int n = out.getNumSamples();
    const int numOut = out.getNumChannels();
    const float* srcL = raw->getReadPointer (0);
    const float* srcR = raw->getReadPointer (raw->getNumChannels() > 1 ? 1 : 0);
    const int fadeLen = (int) std::round (1.0f / fadeStep);

    if (restarted) { residualL = lastL; residualR = lastR; restarted = false; }
    float* outL = out.getWritePointer (0);
    float* outR = numOut >= 2 ? out.getWritePointer (1) : nullptr;

    for (int i = 0; i < n; ++i)
    {
        if (pos >= total) { playing.store (false, std::memory_order_release); break; }

        const float target = stopRequested.load (std::memory_order_relaxed) ? 0.0f : 1.0f;
        gain += juce::jlimit (-fadeStep, fadeStep, target - gain);
        if (target == 0.0f && gain <= 0.0f) { playing.store (false, std::memory_order_release); break; }

        const int remaining = total - pos;
        const float tailFade = remaining < fadeLen ? (float) remaining / (float) fadeLen : 1.0f;
        const float g = gain * tailFade;

        lastL = srcL[pos] * g + residualL;
        lastR = srcR[pos] * g + residualR;
        residualL *= 1.0f - 2.0f * fadeStep;
        residualR *= 1.0f - 2.0f * fadeStep;

        if (outR != nullptr) { outL[i] += lastL; outR[i] += lastR; }
        else                 outL[i] += 0.5f * (lastL + lastR);

        ++pos;
    }

    if (! playing.load (std::memory_order_relaxed)) lastL = lastR = residualL = residualR = 0.0f;
    posAtomic.store (pos);
}
} // namespace gv
