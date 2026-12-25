#pragma once

#include "../PluginProcessor.h"
#include "../Theme.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace gv
{
//==============================================================================
/** Anything that moves. The editor calls tick() once per frame on the message thread; implementations repaint only
    when something visible changed, so an idle editor costs next to nothing. */
struct Animated
{
    virtual ~Animated() = default;
    virtual void tick (float dt) = 0;

    /** Frame-rate independent easing. Returns true while still moving. */
    static bool ease (float& value, float target, float dt, float speed)
    {
        if (value == target) return false;
        value += (target - value) * (1.0f - std::exp (-speed * dt));
        if (std::abs (target - value) < 0.002f) value = target;
        return true;
    }
};

//==============================================================================
class GhostLookAndFeel : public juce::LookAndFeel_V4
{
public:
    GhostLookAndFeel()
    {
        setDefaultSansSerifTypeface (fonts->bodyFace);
        setColour (juce::PopupMenu::backgroundColourId, theme::graphite);
        setColour (juce::PopupMenu::textColourId, theme::bone);
        setColour (juce::PopupMenu::headerTextColourId, theme::ash);
        setColour (juce::PopupMenu::highlightedBackgroundColourId, theme::bone);
        setColour (juce::PopupMenu::highlightedTextColourId, theme::ink);
        setColour (juce::TooltipWindow::backgroundColourId, theme::bone);
        setColour (juce::TooltipWindow::textColourId, theme::ink);
        setColour (juce::TooltipWindow::outlineColourId, theme::ink);
        setColour (juce::TextEditor::backgroundColourId, theme::well);
        setColour (juce::TextEditor::textColourId, theme::bone);
        setColour (juce::TextEditor::highlightColourId, theme::violet.withAlpha (0.6f));
        setColour (juce::TextEditor::highlightedTextColourId, theme::bone);
        setColour (juce::TextEditor::focusedOutlineColourId, theme::ash);
        setColour (juce::CaretComponent::caretColourId, theme::bone);
        setColour (juce::ResizableWindow::backgroundColourId, theme::ink);
    }

    juce::Font getPopupMenuFont() override { return fonts->label (17.0f, 0.03f); }

    /** Buttons: property "accent" (colour) = primary action, "live" = blinking dot in front of the text. */
    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down) override
    {
        const auto r = b.getLocalBounds().toFloat().reduced (0.5f).translated (0.0f, down ? 1.0f : 0.0f);
        const auto accent = accentOf (b);
        const bool on = b.isEnabled(), lit = b.getToggleState();
        auto fill = accent.isTransparent() || ! on ? theme::steel : accent;
        if (lit) fill = theme::bone;
        if (on && over) fill = fill.brighter (0.15f);

        const auto shape = theme::cutRect (r, 7.0f);
        g.setColour (fill.withMultipliedAlpha (on ? 1.0f : 0.45f));
        g.fillPath (shape);
        g.setColour (on && over ? theme::ash : theme::seam.brighter (0.15f));
        if (accent.isTransparent() || ! on) g.strokePath (shape, juce::PathStrokeType (1.0f));
    }

    void drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool down) override
    {
        const auto accent = accentOf (b);
        auto text = theme::bone;
        if (b.getToggleState() || (! accent.isTransparent() && accent.getPerceivedBrightness() > 0.6f)) text = theme::ink;
        if (! b.isEnabled()) text = theme::ash.withAlpha (0.55f);
        g.setColour (text);
        g.setFont (fonts->value (16.0f, 0.07f));
        g.drawText (b.getButtonText(), b.getLocalBounds().translated (0, down ? 1 : 0), juce::Justification::centred);
    }

    void drawLabel (juce::Graphics& g, juce::Label& l) override
    {
        if (l.isBeingEdited()) return;
        g.setColour (l.findColour (juce::Label::textColourId));
        g.setFont (l.getFont());
        g.drawText (l.getText(), l.getLocalBounds(), l.getJustificationType());
    }

    void drawCornerResizer (juce::Graphics& g, int w, int h, bool over, bool) override
    {
        g.setColour (over ? theme::bone : theme::ash.withAlpha (0.6f));
        for (float f : { 0.35f, 0.6f, 0.85f })
            g.drawLine ((float) w * f, (float) h - 2.0f, (float) w - 2.0f, (float) h * f, 1.2f);
    }

private:
    static juce::Colour accentOf (const juce::Button& b)
    {
        return juce::Colour ((juce::uint32) (juce::int64) b.getProperties().getWithDefault ("accent", (juce::int64) 0));
    }
    juce::SharedResourcePointer<theme::Fonts> fonts;
};

//==============================================================================
/** Name, dial, editable value and an optional derived read-out, bound to one parameter. */
class Knob : public juce::Component, public Animated
{
public:
    std::function<juce::String()> note;         // small line under the value ("= 500 ms")

    Knob (juce::AudioProcessorValueTreeState& apvts, const char* paramId, juce::String title, juce::Colour colour, const juce::String& help)
        : param (*apvts.getParameter (paramId)), name (std::move (title)), accent (colour), dial (*this), attachment (param, dial)
    {
        const float zero = param.convertTo0to1 (0.0f);
        origin = param.getNormalisableRange().start < 0.0f && param.getNormalisableRange().end > 0.0f ? zero : 0.0f;

        dial.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        dial.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
        dial.setMouseDragSensitivity (200);
        dial.setDoubleClickReturnValue (true, param.convertFrom0to1 (param.getDefaultValue()));
        dial.setTooltip (help);
        dial.onDragStart = [this] { dragging = true; };
        dial.onDragEnd = [this] { dragging = false; if (onEdited) onEdited(); };
        addAndMakeVisible (dial);

        value.setJustificationType (juce::Justification::centred);
        value.setEditable (true, true, false);
        value.setFont (fonts->value (21.0f));
        value.setColour (juce::Label::textColourId, theme::bone);
        value.setMouseCursor (juce::MouseCursor::IBeamCursor);
        value.setTooltip ("Click to type a value");
        value.onEditorShow = [this] { if (auto* e = value.getCurrentTextEditor()) { e->setJustification (juce::Justification::centred); e->selectAll(); } };
        value.onTextChange = [this]
        {
            param.beginChangeGesture();
            param.setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, param.getValueForText (value.getText())));
            param.endChangeGesture();
            refresh();
            if (onEdited) onEdited();
        };
        addAndMakeVisible (value);

        shown = lastValue = param.getValue();
        refresh();
    }

    std::function<void()> onEdited;             // the user finished a change here (not automation)

    void setNameText (const juce::String& n)    { if (n != name) { name = n; repaint(); } }

    void resized() override
    {
        auto r = getLocalBounds();
        r.removeFromTop (20);
        r.removeFromBottom (16);
        value.setBounds (r.removeFromBottom (24));
        dial.setBounds (r);
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (theme::ash.interpolatedWith (theme::bone, heat));
        g.setFont (fonts->label (15.0f, 0.08f));
        g.drawText (name, 0, 0, getWidth(), 18, juce::Justification::centred);
        g.setColour (theme::ash);
        g.setFont (fonts->label (13.0f, 0.03f));
        g.drawText (noteText, 0, getHeight() - 16, getWidth(), 14, juce::Justification::centred);
    }

    void tick (float dt) override
    {
        const float v = param.getValue();
        if (std::abs (v - lastValue) > 1.0e-5f) { lastValue = v; pulse = 1.0f; }

        bool moving = ease (shown, v, dt, 28.0f);
        moving |= ease (pulse, 0.0f, dt, 3.5f);
        moving |= ease (heat, juce::jmax (pulse, dragging ? 1.0f : 0.0f, dial.isMouseOverOrDragging() ? 0.55f : 0.0f), dt, 16.0f);
        if (moving) repaint();
        refresh();
    }

private:
    struct Dial : public juce::Slider
    {
        explicit Dial (Knob& k) : owner (k) {}
        void paint (juce::Graphics& g) override { owner.paintDial (g, getLocalBounds().toFloat()); }
        Knob& owner;
    };

    void refresh()
    {
        if (! value.isBeingEdited()) value.setText (param.getText (param.getValue(), 32), juce::dontSendNotification);
        const auto n = note ? note() : juce::String();
        if (n != noteText) { noteText = n; repaint(); }
    }

    void paintDial (juce::Graphics& g, juce::Rectangle<float> area) const
    {
        const auto c = area.getCentre();
        const float r = juce::jmin (area.getWidth(), area.getHeight()) * 0.5f - 2.0f;
        const float from = -2.40f, to = 2.40f;                                   // radians, 0 = up
        const auto at = [&] (float p) { return from + p * (to - from); };
        const auto point = [&] (float angle, float radius) { return c.getPointOnCircumference (radius, angle); };

        // scale: lit between the origin (0, or the centre of a bipolar control) and the value
        const int ticks = 32;
        const float lo = juce::jmin (origin, shown), hi = juce::jmax (origin, shown);
        for (int i = 0; i <= ticks; ++i)
        {
            const float p = (float) i / (float) ticks;
            const bool lit = p >= lo - 0.004f && p <= hi + 0.004f;
            g.setColour (lit ? accent.withMultipliedBrightness (0.85f + 0.15f * heat) : theme::seam.brighter (0.12f));
            g.drawLine ({ point (at (p), r), point (at (p), r - (lit ? 6.5f : 4.5f)) }, lit ? 2.4f : 1.5f);
        }

        const float body = r - 11.0f;
        if (heat > 0.01f)
        {
            g.setColour (accent.withAlpha (0.16f * heat));
            g.fillEllipse (juce::Rectangle<float> (2.0f * (body + 5.0f), 2.0f * (body + 5.0f)).withCentre (c));
        }

        // body: milled rim + flat cap
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff3a3a42), c.x, c.y - body, juce::Colour (0xff101013), c.x, c.y + body, false));
        g.fillEllipse (juce::Rectangle<float> (2.0f * body, 2.0f * body).withCentre (c));
        g.setColour (theme::ink.withAlpha (0.55f));
        const float turn = at (shown);
        for (int i = 0; i < 36; ++i)
        {
            const float a = turn + (float) i * juce::MathConstants<float>::twoPi / 36.0f;
            g.drawLine ({ point (a, body - 0.5f), point (a, body - 4.0f) }, 1.3f);
        }
        const float cap = body - 5.5f;
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff2a2a30), c.x, c.y - cap, juce::Colour (0xff19191d), c.x, c.y + cap, false));
        g.fillEllipse (juce::Rectangle<float> (2.0f * cap, 2.0f * cap).withCentre (c));

        g.setColour (theme::bone.interpolatedWith (accent, heat));
        g.drawLine ({ point (turn, body - 1.0f), point (turn, cap * 0.42f) }, 3.6f);
    }

    juce::SharedResourcePointer<theme::Fonts> fonts;
    juce::RangedAudioParameter& param;
    juce::String name, noteText;
    juce::Colour accent;
    Dial dial;
    juce::Label value;
    juce::SliderParameterAttachment attachment;
    float shown = 0.0f, lastValue = 0.0f, pulse = 0.0f, heat = 0.0f, origin = 0.0f;
    bool dragging = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Knob)
};

//==============================================================================
/** Row of exclusive options with a marker that slides, bound to a choice or bool parameter. */
class Segments : public juce::Component, public juce::SettableTooltipClient, public Animated
{
public:
    Segments (juce::AudioProcessorValueTreeState& apvts, const char* paramId, juce::StringArray names, juce::Colour colour)
        : options (std::move (names)), accent (colour),
          attachment (*apvts.getParameter (paramId), [this] (float v) { selected = juce::roundToInt (v); repaint(); })
    {
        attachment.sendInitialUpdate();
        shown = (float) selected;
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    int getSelected() const noexcept { return selected; }

    void tick (float dt) override { if (ease (shown, (float) selected, dt, 22.0f)) repaint(); }

    void paint (juce::Graphics& g) override
    {
        theme::panel (g, getLocalBounds().toFloat(), theme::well, theme::seam, 7.0f);
        const float w = ((float) getWidth() - 6.0f) / (float) options.size();
        const juce::Rectangle<float> marker (3.0f + w * shown, 3.0f, w, (float) getHeight() - 6.0f);
        g.setColour (accent);
        g.fillPath (theme::cutRect (marker, 5.0f));

        g.setFont (fonts->value (15.0f, 0.05f));
        for (int i = 0; i < options.size(); ++i)
        {
            const float closeness = juce::jlimit (0.0f, 1.0f, 1.0f - std::abs (shown - (float) i));
            const auto onText = accent.getPerceivedBrightness() > 0.6f ? theme::ink : theme::bone;
            g.setColour (theme::ash.interpolatedWith (onText, closeness));
            g.drawText (options[i], juce::Rectangle<float> (3.0f + w * (float) i, 0.0f, w, (float) getHeight()), juce::Justification::centred);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        const int i = juce::jlimit (0, options.size() - 1, e.x * options.size() / juce::jmax (1, getWidth()));
        attachment.setValueAsCompleteGesture ((float) (options.size() == 2 && i == selected ? 1 - i : i));   // two options behave like a switch
    }

private:
    juce::SharedResourcePointer<theme::Fonts> fonts;
    juce::StringArray options;
    juce::Colour accent;
    int selected = 0;
    float shown = 0.0f;
    juce::ParameterAttachment attachment;
};

//==============================================================================
/** Small on/off lever with a caption, bound to a bool parameter. */
class Lever : public juce::Component, public juce::SettableTooltipClient, public Animated
{
public:
    Lever (juce::AudioProcessorValueTreeState& apvts, const char* paramId, juce::String text, juce::Colour colour)
        : caption (std::move (text)), accent (colour),
          attachment (*apvts.getParameter (paramId), [this] (float v) { on = v > 0.5f; repaint(); })
    {
        attachment.sendInitialUpdate();
        shown = on ? 1.0f : 0.0f;
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    std::function<void()> onEdited;

    void tick (float dt) override { if (ease (shown, on ? 1.0f : 0.0f, dt, 20.0f)) repaint(); }

    void paint (juce::Graphics& g) override
    {
        const juce::Rectangle<float> slot (0.5f, (float) getHeight() * 0.5f - 8.0f, 34.0f, 16.0f);
        theme::panel (g, slot, theme::well.interpolatedWith (accent.withMultipliedBrightness (0.45f), shown), theme::seam.interpolatedWith (accent, shown), 5.0f);
        g.setColour (theme::ash.interpolatedWith (accent, shown));
        g.fillPath (theme::cutRect ({ slot.getX() + 3.0f + 15.0f * shown, slot.getY() + 3.0f, 13.0f, 10.0f }, 3.0f));
        g.setColour (theme::ash.interpolatedWith (theme::bone, shown));
        g.setFont (fonts->label (15.0f, 0.06f));
        g.drawText (caption, getLocalBounds().withTrimmedLeft (42), juce::Justification::centredLeft);
    }

    void mouseDown (const juce::MouseEvent&) override
    {
        attachment.setValueAsCompleteGesture (on ? 0.0f : 1.0f);
        if (onEdited) onEdited();
    }

private:
    juce::SharedResourcePointer<theme::Fonts> fonts;
    juce::String caption;
    juce::Colour accent;
    bool on = false;
    float shown = 0.0f;
    juce::ParameterAttachment attachment;
};

/** Caption in the top-left corner of a control group. */
inline void drawGroup (juce::Graphics& g, const theme::Fonts& f, juce::Rectangle<int> r, const juce::String& text, juce::Colour accent)
{
    theme::panel (g, r.toFloat());
    g.setColour (accent);
    g.fillRect (r.getX() + 14, r.getY() + 13, 3, 11);
    g.setColour (theme::bone);
    g.setFont (f.display (11.5f, 0.06f));
    g.drawText (text, r.getX() + 23, r.getY() + 9, r.getWidth() - 30, 19, juce::Justification::centredLeft);
}
} // namespace gv
