#pragma once

#include "PluginProcessor.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <memory>

namespace gv
{
class GhostVerbAudioProcessorEditor : public juce::AudioProcessorEditor
{
public:
    explicit GhostVerbAudioProcessorEditor (GhostVerbAudioProcessor&);
    ~GhostVerbAudioProcessorEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    /** Runs the animations for `seconds`. Normally driven by the display refresh; public for offscreen rendering. */
    void advance (float seconds);
    void showPage (int index);

    static constexpr int designWidth = 1000, designHeight = 640;

private:
    class Content;
    GhostVerbAudioProcessor& proc;
    std::unique_ptr<Content> content;
    juce::TooltipWindow tooltips { this, 600 };
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GhostVerbAudioProcessorEditor)
};
} // namespace gv
