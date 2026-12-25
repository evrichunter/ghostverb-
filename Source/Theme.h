#pragma once

#include "BinaryData.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace gv::theme
{
const juce::Colour ink       { 0xff0b0b0d };     // window
const juce::Colour graphite  { 0xff141417 };     // panels
const juce::Colour well      { 0xff08080a };     // displays (sunk)
const juce::Colour steel     { 0xff232328 };     // buttons, knob bodies
const juce::Colour seam      { 0xff2e2e35 };     // hairlines
const juce::Colour bone      { 0xfff1f0ea };     // main text + the ORIGINAL vocal
const juce::Colour ash       { 0xff8d8d97 };     // secondary text
const juce::Colour acid      { 0xffb9ff1e };     // PRE-CHOP
const juce::Colour violet    { 0xff9550ff };     // REVERSE
const juce::Colour alarm     { 0xffff5a45 };

/** Embedded fonts (all SIL OFL). Shared so the typefaces are released with the last editor. */
struct Fonts
{
    static juce::Typeface::Ptr face (const char* data, int size) { return juce::Typeface::createSystemTypefaceFor (data, (size_t) size); }
    static juce::Font make (const juce::Typeface::Ptr& f, float h, float tracking)
    {
        return juce::Font (juce::FontOptions (f).withHeight (h)).withExtraKerningFactor (tracking);
    }

    juce::Typeface::Ptr bodyFace    = face (BinaryData::InterRegular_ttf, BinaryData::InterRegular_ttfSize);
    juce::Typeface::Ptr labelFace   = face (BinaryData::BarlowCondensedSemiBold_ttf, BinaryData::BarlowCondensedSemiBold_ttfSize);
    juce::Typeface::Ptr valueFace   = face (BinaryData::BarlowCondensedBold_ttf, BinaryData::BarlowCondensedBold_ttfSize);
    juce::Typeface::Ptr displayFace = face (BinaryData::GoldmanBold_ttf, BinaryData::GoldmanBold_ttfSize);

    juce::Font body (float h) const                             { return make (bodyFace, h, 0.0f); }
    juce::Font label (float h, float tracking = 0.06f) const    { return make (labelFace, h, tracking); }
    juce::Font value (float h, float tracking = 0.01f) const    { return make (valueFace, h, tracking); }
    juce::Font display (float h, float tracking = 0.02f) const  { return make (displayFace, h, tracking); }
};

/** Rectangle with two cut corners: the one shape every panel, button and display shares. */
inline juce::Path cutRect (juce::Rectangle<float> r, float cut)
{
    juce::Path p;
    p.startNewSubPath (r.getX() + cut, r.getY());
    p.lineTo (r.getRight(), r.getY());
    p.lineTo (r.getRight(), r.getBottom() - cut);
    p.lineTo (r.getRight() - cut, r.getBottom());
    p.lineTo (r.getX(), r.getBottom());
    p.lineTo (r.getX(), r.getY() + cut);
    p.closeSubPath();
    return p;
}

inline void panel (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour fill = graphite, juce::Colour edge = seam, float cut = 9.0f)
{
    const auto p = cutRect (r.reduced (0.5f), cut);
    g.setColour (fill);
    g.fillPath (p);
    g.setColour (edge);
    g.strokePath (p, juce::PathStrokeType (1.0f));
}
} // namespace gv::theme
