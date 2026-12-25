#pragma once

#include "AudioCaptureEngine.h"
#include "AudioRenderer.h"
#include "Params.h"
#include "PreChopEngine.h"
#include "Presets.h"
#include "PreviewPlayer.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>

namespace gv
{
class GhostVerbAudioProcessor : public juce::AudioProcessor,
                                private juce::Timer
{
public:
    enum class PreviewKind { None = 0, Selection = 1, Result = 2, Chops = 3 };

    struct HostInfo { double bpm; int numerator; int denominator; bool tempoFromHost; };

    GhostVerbAudioProcessor();
    ~GhostVerbAudioProcessor() override;

    // AudioProcessor
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    void reset() override                       { preChop.reset(); }
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using juce::AudioProcessor::processBlock;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using juce::AudioProcessor::processBlockBypassed;
    bool supportsDoublePrecisionProcessing() const override { return false; }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "GHOST VERB"; }
    bool acceptsMidi() const override  { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override;
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    // Host tempo / time signature (written in processBlock, read by the UI; lock-free)
    HostInfo getHostInfo() const noexcept;

    // Selection (sample indices into the capture; start = attack reference)
    void setSelection (int startSample, int endSample) noexcept;
    void getSelection (int& startSample, int& endSample) const noexcept;
    void ensureSelection();   // sets a sensible default whenever a new capture exists

    // Message-thread actions
    bool startCapture();
    void stopCapture();
    juce::String generate();                    // empty string = started OK, otherwise the error to show
    bool previewSelection();
    bool previewResult();
    void stopPreview();
    PreviewKind getPreviewKind() const noexcept;
    float getPreviewPosition() const noexcept   { return preview.getPosition(); }
    void setCaptureLimitSeconds (double s);

    juce::File makeTempFile (int lengthIndex, double bpm);

    /** File to hand to the DAW. It is a copy in a permanent folder: a playlist clip keeps pointing at the file it was
        dropped from, and the temp folder is deleted with the plugin. Returns an empty File and fills `error` on failure. */
    juce::File getFileForDrag (juce::String& error);
    juce::File rendersFolder;

    /** True when a control, the selection or the tempo changed since the current result was rendered. */
    bool isResultStale() const;

    //==== Pre-Chop
    PreChopSettings getPreChopSettings() const noexcept;
    PreChopPattern getPreChopPattern() const noexcept    { return PreChopPattern::make (getPreChopSettings(), getRate()); }
    double getRate() const noexcept                      { return currentSampleRate > 0.0 ? currentSampleRate : 48000.0; }
    double getLookaheadSeconds() const noexcept;          // the choice, whether or not it is engaged

    /** Switch used by the editor. Unlike automation, switching off here also gives the latency back to the host. */
    void setPreChopFromEditor (bool shouldBeOn);
    /** Raises the lookahead choice if the current pattern does not fit. */
    void fitLookahead();
    /** Applies the wanted latency and tells the host. Message thread / setup only. */
    void updateLatency();

    /** The word shown in the timeline: what the chop WAV is made of. Set by the editor. */
    void selectWord (std::int64_t onset) noexcept        { selectedWord = onset; }
    bool hasChops() const noexcept                       { return preChop.hasWord (selectedWord); }
    /** The current pattern as audio: exactly PRE-ROLL long, so its END goes on the attack. No lookahead limit here.
        `withWord` appends the start of the word itself (audition only). Empty if there is no word. */
    juce::AudioBuffer<float> renderChops (bool withWord) const;
    juce::File getChopsFileForDrag (juce::String& error);
    bool previewChops();

    bool loadPreset (const PresetManager::Entry&);
    void stepPreset (int delta);

    juce::AudioProcessorValueTreeState apvts;
    AudioCaptureEngine capture;
    AudioRenderer renderer;
    PreChopEngine preChop;
    PresetManager presets;

    // editor state that is saved with the session
    std::atomic<float> editorScale { 1.0f };
    std::atomic<int> editorPage { 0 };

private:
    void timerCallback() override                        { updateLatency(); }
    void readHost() noexcept;
    void setPlainValue (const char* id, float value);
    void presetLoaded();
    AudioRenderer::Key currentKey() const;

    struct Raw { std::atomic<float> *on, *sens, *threshold, *length, *reps, *sync, *rate, *rateMs, *preRoll, *mix, *lookahead, *bypass; } raw {};
    /** Latency stays engaged once PRE-CHOP has been on, so automating the switch never moves the plugin in time. */
    std::atomic<bool> lookaheadArmed { false };
    std::weak_ptr<const AudioRenderer::Output> draggedOutput;
    juce::File draggedFile;
    std::int64_t selectedWord = -1;                      // message thread
    std::vector<double> draggedChopsKey;
    juce::File draggedChopsFile;

    PreviewPlayer preview;
    std::atomic<double> hostBpm { kFallbackBpm };
    std::atomic<int> hostNum { kFallbackNumerator }, hostDen { kFallbackDenominator };
    std::atomic<bool> hostTempoKnown { false };
    std::atomic<int> selStart { 0 }, selEnd { 0 }, selSerial { -1 };
    std::atomic<int> previewKind { 0 };
    std::atomic<int> tempCounter { 0 };
    double currentSampleRate = 0.0;
    juce::File sessionDir;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GhostVerbAudioProcessor)
};
} // namespace gv
