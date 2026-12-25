#pragma once

#include "LiveFeed.h"
#include "PreChopPattern.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <array>
#include <atomic>
#include <vector>

namespace gv
{
/** Finds where a vocal starts. Fed one sample at a time, so the result does not depend on the host buffer size.

    A fast peak follower is compared with a slow one (the "background"). An onset needs
      - the fast level above THRESHOLD, and
      - a jump over the background that SENSITIVITY sets (20 dB .. 3 dB), and
      - energy that is still there 12-25 ms later (rejects clicks and pops). */
class OnsetDetector
{
public:
    static constexpr double confirmSeconds = 0.025;

    void prepare (double sampleRate) noexcept;
    void reset() noexcept;
    void setControls (float sensitivity, float thresholdDb) noexcept;
    void holdUntil (std::int64_t sample) noexcept   { blockedUntil = sample; }

    /** Returns true when an onset is confirmed; candidate() is then the sample where the level crossed. */
    bool process (float x, std::int64_t now) noexcept;

    std::int64_t candidate() const noexcept         { return candidateAt; }
    float backgroundAtCandidate() const noexcept    { return candidateSlow; }
    float thresholdGain() const noexcept            { return threshold; }
    int minGapSamples() const noexcept              { return minGap; }

private:
    double sr = 48000.0;
    float hpCoeff = 0.0f, hpX = 0.0f, hpY = 0.0f;
    float fast = 0.0f, slow = 0.0f, fastRelease = 0.0f, slowAttack = 0.0f, slowRelease = 0.0f;
    float threshold = 0.025f, rise = 4.0f, candidateSlow = 0.0f, peakInConfirm = 0.0f;
    float lastSens = -1.0f, lastThr = 1000.0f;
    double energy = 0.0;
    int confirmLen = 1, energyFrom = 0, confirmPos = -1, minGap = 1;
    std::int64_t candidateAt = 0, blockedUntil = 0;
};

/** PRE-CHOP: repeats the first instants of a vocal BEFORE the vocal itself.

    How it can sound before something that has not happened yet: the whole signal is delayed by the lookahead and that
    delay is reported to the host as latency, so after compensation the vocal is exactly where it always was. Onsets are
    detected on the undelayed input; by the time the vocal leaves the delay, its beginning has already been read back
    from the same ring buffer and placed at onset - PRE-ROLL + k * RATE.

    process() is real-time safe: no allocation, no locks, fixed worst-case work. */
class PreChopEngine
{
public:
    /** Time the detector needs after an onset: 25 ms to confirm + 40 ms of back-tracking to the real start + slack. */
    static constexpr double analysisSeconds = 0.070;
    static constexpr double backtrackSeconds = 0.040;

    void prepare (double sampleRate);                                  // allocates
    void reset() noexcept;                                             // forgets the audio history, keeps the latency

    /** Lookahead in seconds, 0 = none. Any thread; the audio thread cross-fades to the new delay. */
    void setLookahead (double seconds) noexcept;
    static int latencySamples (double lookaheadSeconds, double sampleRate) noexcept;

    /** `audible` = false plays only the original (bypass / compare), still latency-aligned. */
    void process (juce::AudioBuffer<float>&, const PreChopSettings&, bool enabled, bool audible) noexcept;

    LiveFeed feed;

    /** Copy of the first `wordSeconds` of a detected word (its onset identifies it), or an empty buffer if it is still being
        recorded or no longer kept. Words are kept whether or not the live module is on. Message thread. */
    juce::AudioBuffer<float> copyWord (std::int64_t onset) const;
    bool hasWord (std::int64_t onset) const noexcept;
    static constexpr double wordSeconds = 0.5;                         // = longest CHOP LENGTH

private:
    static constexpr int chunkSize = 256;
    static constexpr int maxSequences = 128;                           // > lookahead / shortest possible gap

    struct Sequence { std::int64_t onset = 0; PreChopPattern pattern; int maxOffset = 0; };

    void processChunk (float* left, float* right, int n, const PreChopSettings&, bool enabled, bool audible) noexcept;
    void trigger (const PreChopSettings&, bool live) noexcept;
    void storeFinishedWords() noexcept;
    std::int64_t findStart (std::int64_t from, float background) const noexcept;
    void addChops (float* const* out, int numCh, int n, std::int64_t outPos) noexcept;
    float ringAt (int ch, std::int64_t pos) const noexcept
    {
        return pos >= validFrom ? ring[(size_t) ch][(size_t) (pos & ringMask)] : 0.0f;
    }

    double sr = 0.0;
    std::array<std::vector<float>, 2> ring;
    std::int64_t ringMask = 0, writePos = 0, validFrom = 0, lastOnset = 0;

    std::atomic<int> targetLookahead { 0 };                            // samples, without the analysis time
    std::atomic<double> targetSeconds { 0.0 };
    int analysis = 0, lookahead = 0, nextLookahead = 0;                // audio thread
    int fadeLen = 1, fadePos = 0;
    bool fading = false;

    OnsetDetector detector;
    std::array<Sequence, maxSequences> sequences;
    int seqStart = 0, seqCount = 0;

    // Recent words for drag & drop. The audio thread only try-locks (and simply retries on the next block).
    static constexpr int numWords = 16;
    struct Word { std::vector<float> left, right; std::atomic<std::int64_t> onset { -1 }; };
    std::array<Word, numWords> words;
    std::array<std::int64_t, numWords> waiting {};                     // onsets whose audio is still coming in
    int numWaiting = 0, nextWord = 0, wordLength = 0;
    juce::SpinLock wordLock;

    juce::SmoothedValue<float> chopGain;
    std::array<float, chunkSize> gains {};
};
} // namespace gv
