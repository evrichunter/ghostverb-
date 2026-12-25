#include "PreChopEngine.h"

namespace gv
{
//==============================================================================
void OnsetDetector::prepare (double sampleRate) noexcept
{
    sr = sampleRate;
    auto coeff = [this] (double seconds) { return (float) (1.0 - std::exp (-1.0 / (seconds * sr))); };
    hpCoeff = (float) std::exp (-2.0 * juce::MathConstants<double>::pi * 90.0 / sr);     // ignores rumble and pops
    fastRelease = coeff (0.015);
    slowAttack = coeff (0.120);
    slowRelease = coeff (0.120);
    confirmLen = juce::jmax (2, (int) (confirmSeconds * sr));
    energyFrom = confirmLen / 2;
    lastSens = -1.0f;
    reset();
}

void OnsetDetector::reset() noexcept
{
    hpX = hpY = fast = slow = candidateSlow = peakInConfirm = 0.0f;
    energy = 0.0;
    confirmPos = -1;
    blockedUntil = 0;
}

void OnsetDetector::setControls (float sens, float thrDb) noexcept
{
    if (sens == lastSens && thrDb == lastThr) return;
    lastSens = sens; lastThr = thrDb;
    sens = std::isfinite (sens) ? juce::jlimit (0.0f, 1.0f, sens) : 0.5f;
    thrDb = std::isfinite (thrDb) ? juce::jlimit (-80.0f, 0.0f, thrDb) : -32.0f;
    threshold = juce::Decibels::decibelsToGain (thrDb, -100.0f);
    rise = juce::Decibels::decibelsToGain (20.0f - 17.0f * sens);
    minGap = (int) ((0.35 - 0.26 * (double) sens) * sr);
}

bool OnsetDetector::process (float x, std::int64_t now) noexcept
{
    if (! std::isfinite (x)) x = 0.0f;
    hpY = hpCoeff * (hpY + x - hpX);
    hpX = x;
    const float a = std::abs (hpY);

    fast = a > fast ? a : fast + fastRelease * (a - fast);
    slow += (fast > slow ? slowAttack : slowRelease) * (fast - slow);

    if (confirmPos >= 0)
    {
        peakInConfirm = juce::jmax (peakInConfirm, fast);
        if (confirmPos >= energyFrom) energy += (double) hpY * hpY;
        if (++confirmPos < confirmLen) return false;

        confirmPos = -1;
        const double rms = std::sqrt (energy / (double) (confirmLen - energyFrom));
        if (rms < (double) threshold * 0.35) return false;      // it was a click: keep listening

        slow = juce::jmax (slow, peakInConfirm);                // the word is the background now
        return true;
    }

    if (now < blockedUntil) { slow = juce::jmax (slow, fast); return false; }     // still the same word: it may keep growing

    if (fast > threshold && fast > slow * rise)
    {
        candidateAt = now;
        candidateSlow = slow;
        confirmPos = 0;
        energy = 0.0;
        peakInConfirm = fast;
    }
    return false;
}

//==============================================================================
int PreChopEngine::latencySamples (double seconds, double sampleRate) noexcept
{
    if (seconds <= 0.0 || sampleRate <= 0.0) return 0;
    return (int) std::ceil (juce::jmin (seconds, kMaxLookaheadSeconds) * sampleRate) + (int) std::ceil (analysisSeconds * sampleRate);
}

void PreChopEngine::prepare (double sampleRate)
{
    if (sampleRate <= 0.0) return;

    if (sampleRate != sr)
    {
        const int needed = latencySamples (kMaxLookaheadSeconds, sampleRate) + 2 * chunkSize + 64;
        const auto size = (size_t) juce::nextPowerOfTwo (needed);
        for (auto& r : ring) r.assign (size, 0.0f);
        ringMask = (std::int64_t) size - 1;
        sr = sampleRate;

        const juce::SpinLock::ScopedLockType sl (wordLock);
        wordLength = (int) std::ceil (wordSeconds * sr);
        for (auto& w : words) { w.left.assign ((size_t) wordLength, 0.0f); w.right.assign ((size_t) wordLength, 0.0f); }
    }

    for (auto& w : words) w.onset.store (-1);
    writePos = 0;
    lastOnset = 0;
    analysis = (int) std::ceil (analysisSeconds * sr);
    fadeLen = juce::jmax (1, (int) (0.012 * sr));
    detector.prepare (sr);
    chopGain.reset (sr, 0.015);
    chopGain.setCurrentAndTargetValue (0.0f);
    feed.prepare (sr);
    reset();

    // nothing is playing yet: no cross-fade needed
    setLookahead (targetSeconds.load());
    lookahead = nextLookahead = targetLookahead.load();
    fading = false;
}

void PreChopEngine::reset() noexcept
{
    validFrom = writePos;
    lastOnset = writePos;
    seqStart = seqCount = 0;
    numWaiting = 0;
    detector.reset();
}

void PreChopEngine::setLookahead (double seconds) noexcept
{
    targetSeconds.store (seconds);
    targetLookahead.store (sr > 0.0 && seconds > 0.0 ? latencySamples (seconds, sr) - (int) std::ceil (analysisSeconds * sr) : 0);
}

void PreChopEngine::process (juce::AudioBuffer<float>& buffer, const PreChopSettings& s, bool enabled, bool audible) noexcept
{
    const int numCh = buffer.getNumChannels();
    if (ringMask == 0 || numCh <= 0) return;

    float* l = buffer.getWritePointer (0);
    float* r = numCh > 1 ? buffer.getWritePointer (1) : nullptr;
    for (int pos = 0, total = buffer.getNumSamples(); pos < total;)     // any host block size works
    {
        const int n = juce::jmin (chunkSize, total - pos);
        processChunk (l + pos, r != nullptr ? r + pos : nullptr, n, s, enabled, audible);
        pos += n;
    }
}

void PreChopEngine::processChunk (float* left, float* right, int n, const PreChopSettings& s, bool enabled, bool audible) noexcept
{
    float* out[2] = { left, right };
    const int numCh = right != nullptr ? 2 : 1;

    // ---- a new lookahead was requested (only one cross-fade at a time)
    if (! fading)
    {
        const int wanted = targetLookahead.load (std::memory_order_relaxed);
        if (wanted != lookahead) { nextLookahead = wanted; fading = true; fadePos = 0; }
    }

    const bool active = enabled && lookahead > 0 && ! fading;
    detector.setControls (s.sensitivity, s.thresholdDb);

    // ---- write + analyse the undelayed input
    for (int i = 0; i < n; ++i)
    {
        const std::int64_t now = writePos + i;
        float level = 0.0f, mid = 0.0f;
        for (int ch = 0; ch < 2; ++ch)
        {
            float x = out[juce::jmin (ch, numCh - 1)][i];
            if (! std::isfinite (x)) x = 0.0f;
            ring[(size_t) ch][(size_t) (now & ringMask)] = x;
            level = juce::jmax (level, std::abs (x));
            mid = std::abs (x) > std::abs (mid) ? x : mid;              // loudest channel: hard-panned vocals trigger too
        }
        feed.pushSample (level);
        if (detector.process (mid, now)) trigger (s, active);
    }
    const std::int64_t blockStart = writePos;
    writePos += n;
    if (numWaiting > 0) storeFinishedWords();

    chopGain.setTargetValue (enabled && audible ? (std::isfinite (s.mix) ? juce::jlimit (0.0f, 4.0f, s.mix) : 1.0f) : 0.0f);
    for (int i = 0; i < n; ++i) gains[(size_t) i] = chopGain.getNextValue();

    const auto delayFor = [this] (int la) { return la > 0 ? la + analysis : 0; };

    if (! fading)
    {
        const int d = delayFor (lookahead);
        feed.setOutputPosition (blockStart + n - d);
        if (d == 0) return;                                             // no lookahead: the buffer is not touched at all

        for (int ch = 0; ch < numCh; ++ch)
            for (int i = 0; i < n; ++i) out[ch][i] = ringAt (ch, blockStart + i - d);

        addChops (out, numCh, n, blockStart - d);
        if (! enabled && ! chopGain.isSmoothing()) seqCount = 0;
        return;
    }

    // ---- cross-fade between two delay times; sequences belong to the old one and fade out with it
    const int d0 = delayFor (lookahead), d1 = delayFor (nextLookahead);
    for (int i = 0; i < n; ++i)
        gains[(size_t) i] *= 1.0f - juce::jmin (1.0f, (float) (fadePos + i) / (float) fadeLen);

    for (int ch = 0; ch < numCh; ++ch)
        for (int i = 0; i < n; ++i)
        {
            const float f = juce::jmin (1.0f, (float) (fadePos + i) / (float) fadeLen);
            out[ch][i] = (1.0f - f) * ringAt (ch, blockStart + i - d0) + f * ringAt (ch, blockStart + i - d1);
        }
    if (lookahead > 0) addChops (out, numCh, n, blockStart - d0);

    fadePos += n;
    if (fadePos >= fadeLen)
    {
        fading = false;
        lookahead = nextLookahead;
        seqStart = seqCount = 0;
        lastOnset = writePos;
    }
    feed.setOutputPosition (blockStart + n - d1);
}

//==============================================================================
/** Walks back from the threshold crossing to where the sound really starts, so the consonant is not cut off. */
std::int64_t PreChopEngine::findStart (std::int64_t from, float background) const noexcept
{
    const float floorLevel = juce::jmax (detector.thresholdGain() * 0.18f, background * 1.5f);
    const int hop = juce::jmax (1, (int) (sr * 0.001));
    const int maxHops = (int) (backtrackSeconds * 1000.0) - 1;
    std::int64_t start = from;

    for (int h = 1, quiet = 0; h <= maxHops && quiet < 4; ++h)
    {
        const std::int64_t a = from - (std::int64_t) h * hop;
        if (a < juce::jmax (validFrom, lastOnset)) break;
        float peak = 0.0f;
        for (int i = 0; i < hop; ++i)
            peak = juce::jmax (peak, std::abs (ringAt (0, a + i)), std::abs (ringAt (1, a + i)));
        if (peak > floorLevel) { start = a; quiet = 0; }
        else ++quiet;
    }
    return start;
}

void PreChopEngine::trigger (const PreChopSettings& s, bool live) noexcept
{
    const std::int64_t onset = findStart (detector.candidate(), detector.backgroundAtCandidate());
    const auto pattern = PreChopPattern::make (s, sr);

    // Words closer together than the PRE-ROLL: this one gets the chops that fit after the previous word came in,
    // so two sequences never play at the same time.
    const int maxOffset = (int) juce::jmin<std::int64_t> (live ? lookahead : 0, onset - lastOnset);
    detector.holdUntil (onset + detector.minGapSamples());
    lastOnset = onset;

    if (numWaiting < numWords) waiting[(size_t) numWaiting++] = onset;

    if (live && seqCount < maxSequences)
    {
        sequences[(size_t) ((seqStart + seqCount) % maxSequences)] = { onset, pattern, maxOffset };
        ++seqCount;
    }
    feed.pushTrigger ({ onset, pattern, maxOffset });
}

void PreChopEngine::storeFinishedWords() noexcept
{
    if (writePos < waiting[0] + wordLength) return;
    const juce::SpinLock::ScopedTryLockType sl (wordLock);
    if (! sl.isLocked()) return;                                                   // the editor is copying: next block

    auto& w = words[(size_t) nextWord];                                            // one per block keeps the cost flat
    for (int i = 0; i < wordLength; ++i)
    {
        w.left[(size_t) i] = ringAt (0, waiting[0] + i);
        w.right[(size_t) i] = ringAt (1, waiting[0] + i);
    }
    w.onset.store (waiting[0], std::memory_order_release);
    nextWord = (nextWord + 1) % numWords;
    --numWaiting;
    for (int i = 0; i < numWaiting; ++i) waiting[(size_t) i] = waiting[(size_t) i + 1];
}

bool PreChopEngine::hasWord (std::int64_t onset) const noexcept
{
    if (onset < 0) return false;
    for (const auto& w : words) if (w.onset.load (std::memory_order_acquire) == onset) return true;
    return false;
}

juce::AudioBuffer<float> PreChopEngine::copyWord (std::int64_t onset) const
{
    juce::AudioBuffer<float> out (2, juce::jmax (0, (int) std::ceil (wordSeconds * sr)));      // allocate before locking
    const juce::SpinLock::ScopedLockType sl (wordLock);
    if (onset >= 0 && out.getNumSamples() == wordLength)
        for (const auto& w : words)
            if (w.onset.load() == onset)
            {
                out.copyFrom (0, 0, w.left.data(), wordLength);
                out.copyFrom (1, 0, w.right.data(), wordLength);
                return out;
            }
    return {};
}

void PreChopEngine::addChops (float* const* out, int numCh, int n, std::int64_t outPos) noexcept
{
    for (int q = 0; q < seqCount; ++q)
    {
        const auto& seq = sequences[(size_t) ((seqStart + q) % maxSequences)];
        if (seq.onset - seq.pattern.preRoll >= outPos + n) continue;               // not yet

        for (int k = 0; k < seq.pattern.count; ++k)
        {
            if (! seq.pattern.plays (k, seq.maxOffset)) continue;
            const int len = seq.pattern.lengthOf (k);
            const std::int64_t start = seq.onset - seq.pattern.offset (k);
            const int from = (int) juce::jmax<std::int64_t> (0, start - outPos);
            const int to = (int) juce::jmin<std::int64_t> (n, start + len - outPos);
            for (int i = from; i < to; ++i)
            {
                const int c = (int) (outPos + i - start);                          // position inside the chop
                const float g = gains[(size_t) i] * PreChopPattern::window (c, len, sr);
                for (int ch = 0; ch < numCh; ++ch) out[ch][i] += g * ringAt (ch, seq.onset + c);
            }
        }
    }

    while (seqCount > 0 && sequences[(size_t) seqStart].onset <= outPos + n)       // vocal reached: sequence done
    {
        seqStart = (seqStart + 1) % maxSequences;
        --seqCount;
    }
}
} // namespace gv
