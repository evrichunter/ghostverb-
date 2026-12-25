#pragma once

#include "Params.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <vector>

namespace gv
{
/** Factory + user presets. Message thread only. A preset is a set of parameter values; anything it does not mention goes
    to its default, so presets always sound the same no matter what was loaded before. The comparison switch and the
    lookahead are never part of a preset (the processor fits the lookahead to the pattern). */
class PresetManager
{
public:
    struct Entry { juce::String name, category; juce::File file; };     // file is empty for factory presets

    explicit PresetManager (juce::AudioProcessorValueTreeState& s);

    std::vector<Entry> list() const;                                    // factory first, then the user folder
    bool load (const Entry&);
    bool loadRelative (int delta);                                      // previous / next, wraps around
    bool save (const juce::File&);

    juce::String getName() const;
    void setNameFromSession (const juce::String&);
    bool isModified() const;

    static juce::File userFolder();
    static constexpr const char* extension = ".gvpreset";

private:
    using Values = std::vector<std::pair<juce::String, float>>;         // parameter id -> real-world value
    void apply (const Values&);
    std::vector<float> snapshot() const;
    static bool isPresetParameter (const juce::String& id);

    juce::AudioProcessorValueTreeState& state;
    mutable juce::CriticalSection nameLock;                             // the host may save the session from another thread
    juce::String name;
    std::vector<float> reference;                                       // values right after loading
};
} // namespace gv
