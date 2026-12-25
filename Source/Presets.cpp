#include "Presets.h"

namespace gv
{
namespace
{
    struct Factory { const char* name; const char* category; std::vector<std::pair<const char*, float>> values; };

    // rate indices (see kRates)
    enum : int { r4, r8d, r4t, r8, r16d, r8t, r16, r16t, r32, r32t, r64 };

    const std::vector<Factory>& factoryPresets()
    {
        using namespace ids;
        static const std::vector<Factory> presets {
            { "Init", "START", {} },

            { "Classic P-P-P-P",  "PRE-CHOP", { { pcOn, 1 }, { pcRate, r16 },  { pcReps, 4 },  { pcLength, 100 }, { pcMix, 1.0f } } },
            { "Trap Triplets",    "PRE-CHOP", { { pcOn, 1 }, { pcRate, r16t }, { pcReps, 6 },  { pcLength, 70 },  { pcMix, 0.95f } } },
            { "Dembow Push",      "PRE-CHOP", { { pcOn, 1 }, { pcRate, r16d }, { pcReps, 3 },  { pcLength, 140 }, { pcMix, 1.0f } } },
            { "Slow Flex",        "PRE-CHOP", { { pcOn, 1 }, { pcRate, r8 },   { pcReps, 4 },  { pcLength, 190 }, { pcMix, 0.9f } } },
            { "Machine Gun",      "PRE-CHOP", { { pcOn, 1 }, { pcRate, r32 },  { pcReps, 8 },  { pcLength, 48 },  { pcMix, 0.9f } } },
            { "Drop Gap",         "PRE-CHOP", { { pcOn, 1 }, { pcRate, r16 },  { pcReps, 4 },  { pcPreRoll, 6 },  { pcLength, 95 }, { pcMix, 1.0f } } },
            { "Double Tap",       "PRE-CHOP", { { pcOn, 1 }, { pcRate, r8 },   { pcReps, 2 },  { pcLength, 120 }, { pcMix, 0.85f } } },
            { "Buzz Riser",       "PRE-CHOP", { { pcOn, 1 }, { pcRate, r64 },  { pcReps, 16 }, { pcLength, 26 },  { pcMix, 0.75f } } },
            { "Every Syllable",   "PRE-CHOP", { { pcOn, 1 }, { pcRate, r32 },  { pcReps, 2 },  { pcLength, 55 },  { pcSens, 0.9f }, { pcThreshold, -38 }, { pcMix, 0.8f } } },

            { "Vocal Lift",       "REVERSE",  { { length, 1 }, { size, 0.45f }, { tone, 0.60f }, { width, 1.2f }, { lowCut, 180 } } },
            { "Tight Suck-In",    "REVERSE",  { { length, 0 }, { size, 0.25f }, { tone, 0.70f }, { width, 0.9f }, { lowCut, 220 } } },
            { "Ghost Cathedral",  "REVERSE",  { { length, 2 }, { size, 0.85f }, { tone, 0.45f }, { width, 1.6f }, { lowCut, 140 } } },
            { "Dark Tunnel",      "REVERSE",  { { length, 2 }, { size, 0.65f }, { tone, 0.18f }, { width, 0.8f }, { lowCut, 90 } } },
            { "Air Only",         "REVERSE",  { { length, 1 }, { size, 0.55f }, { tone, 0.95f }, { width, 1.8f }, { lowCut, 480 }, { output, 3 } } },

            { "Ghost Stutter",    "COMBO",    { { length, 1 }, { size, 0.50f }, { tone, 0.55f }, { width, 1.4f }, { lowCut, 200 }, { output, -3 },
                                                { pcPrint, 1 }, { pcRate, r16 }, { pcReps, 4 }, { pcLength, 90 }, { pcMix, 0.9f } } },
            { "Swell Into Drop",  "COMBO",    { { length, 2 }, { size, 0.75f }, { tone, 0.50f }, { width, 1.5f }, { lowCut, 160 }, { output, -4 },
                                                { pcPrint, 1 }, { pcRate, r16t }, { pcReps, 6 }, { pcPreRoll, 9 }, { pcLength, 65 }, { pcMix, 0.9f } } },
        };
        return presets;
    }
}

PresetManager::PresetManager (juce::AudioProcessorValueTreeState& s) : state (s), name ("Init"), reference (snapshot()) {}

bool PresetManager::isPresetParameter (const juce::String& id) { return id != ids::bypass && id != ids::pcLookahead; }

juce::File PresetManager::userFolder()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Spoiler").getChildFile ("Presets");
}

std::vector<PresetManager::Entry> PresetManager::list() const
{
    std::vector<Entry> out;
    for (const auto& f : factoryPresets()) out.push_back ({ f.name, f.category, {} });

    auto files = userFolder().findChildFiles (juce::File::findFiles, false, juce::String ("*") + extension);
    files.addArray (juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("GhostVerb/Presets")      // saved before the plugin was renamed
                        .findChildFiles (juce::File::findFiles, false, juce::String ("*") + extension));
    files.sort();
    for (const auto& f : files) out.push_back ({ f.getFileNameWithoutExtension(), "USER", f });
    return out;
}

std::vector<float> PresetManager::snapshot() const
{
    std::vector<float> v;
    for (auto* p : state.processor.getParameters())
        if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (p); r != nullptr && isPresetParameter (r->paramID))
            v.push_back (r->getValue());
    return v;
}

void PresetManager::apply (const Values& values)
{
    for (auto* p : state.processor.getParameters())
    {
        auto* r = dynamic_cast<juce::RangedAudioParameter*> (p);
        if (r == nullptr || ! isPresetParameter (r->paramID)) continue;

        float target = r->getDefaultValue();
        for (const auto& [id, value] : values)
            if (id == r->paramID && std::isfinite (value)) target = r->convertTo0to1 (r->getNormalisableRange().snapToLegalValue (value));

        if (! juce::approximatelyEqual (target, r->getValue()))
        {
            r->beginChangeGesture();
            r->setValueNotifyingHost (target);
            r->endChangeGesture();
        }
    }
    reference = snapshot();
}

bool PresetManager::load (const Entry& e)
{
    Values values;
    if (e.file == juce::File())
    {
        const auto& all = factoryPresets();
        const auto it = std::find_if (all.begin(), all.end(), [&] (const Factory& f) { return e.name == f.name; });
        if (it == all.end()) return false;
        for (const auto& [id, v] : it->values) values.emplace_back (id, v);
    }
    else
    {
        const auto xml = juce::parseXML (e.file);
        if (xml == nullptr || ! xml->hasTagName ("GHOSTVERB_PRESET")) return false;
        for (auto* c : xml->getChildWithTagNameIterator ("PARAM"))
            values.emplace_back (c->getStringAttribute ("id"), (float) c->getDoubleAttribute ("value"));
    }
    apply (values);
    const juce::ScopedLock sl (nameLock);
    name = e.name;
    return true;
}

bool PresetManager::loadRelative (int delta)
{
    const auto all = list();
    const auto current = getName();
    int index = 0;
    for (int i = 0; i < (int) all.size(); ++i) if (all[(size_t) i].name == current) index = i;
    const int n = (int) all.size();
    return load (all[(size_t) (((index + delta) % n + n) % n)]);
}

bool PresetManager::save (const juce::File& target)
{
    const auto file = target.withFileExtension (extension);
    if (! file.getParentDirectory().createDirectory()) return false;

    juce::XmlElement xml ("GHOSTVERB_PRESET");
    xml.setAttribute ("version", 1);
    for (auto* p : state.processor.getParameters())
        if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (p); r != nullptr && isPresetParameter (r->paramID))
        {
            auto* c = xml.createNewChildElement ("PARAM");
            c->setAttribute ("id", r->paramID);
            c->setAttribute ("value", (double) r->convertFrom0to1 (r->getValue()));
        }
    if (! xml.writeTo (file)) return false;

    reference = snapshot();
    const juce::ScopedLock sl (nameLock);
    name = file.getFileNameWithoutExtension();
    return true;
}

juce::String PresetManager::getName() const { const juce::ScopedLock sl (nameLock); return name; }

void PresetManager::setNameFromSession (const juce::String& n)
{
    auto values = snapshot();
    const juce::ScopedLock sl (nameLock);
    reference = std::move (values);
    name = n;
}

bool PresetManager::isModified() const
{
    const auto now = snapshot();
    const juce::ScopedLock sl (nameLock);
    for (size_t i = 0; i < juce::jmin (now.size(), reference.size()); ++i)
        if (std::abs (now[i] - reference[i]) > 1.0e-4f) return true;
    return false;
}
} // namespace gv
