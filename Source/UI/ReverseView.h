#pragma once

#include "Widgets.h"

namespace gv
{
/** Draws the live input as it scrolls by (used wherever there is no recorded audio to show). */
inline void drawLiveInput (juce::Graphics& g, const LiveFeed& feed, juce::Rectangle<float> r, juce::Colour colour, double seconds)
{
    const float pitch = 4.0f;
    const int columns = (int) (r.getWidth() / pitch);
    const int group = juce::jmax (1, (int) std::ceil (seconds * 1000.0 / columns));
    const auto last = feed.getBinsWritten() / group;                    // whole groups only: columns never change shape while scrolling
    for (int c = 0; c < columns; ++c)
    {
        const auto idx = last - columns + c;
        float peak = 0.0f;
        for (int k = 0; k < group; ++k) peak = juce::jmax (peak, feed.getBin (idx * group + k));
        const float h = juce::jmax (1.0f, juce::jmin (1.0f, std::sqrt (peak)) * r.getHeight());
        g.setColour (colour.withMultipliedAlpha (0.25f + 0.75f * (float) c / (float) columns));
        g.fillRect (r.getX() + (float) c * pitch, r.getCentreY() - h * 0.5f, pitch - 1.5f, h);
    }
}

//==============================================================================
/** The captured audio with its two markers, plus the generated swell drawn where it belongs: ending on ATTACK. */
class CaptureDisplay : public juce::Component, public Animated
{
public:
    explicit CaptureDisplay (GhostVerbAudioProcessor& p) : proc (p) {}

    void tick (float dt) override
    {
        using State = AudioCaptureEngine::State;
        const auto state = proc.capture.getState();
        const auto out = proc.renderer.getOutput();
        const bool rendering = proc.renderer.getStatus() == AudioRenderer::Status::Rendering;
        const auto preview = proc.getPreviewKind();
        const auto bins = proc.preChop.feed.getBinsWritten();
        bool dirty = false;

        if (state != lastState) { lastState = state; dirty = true; }
        if (state == State::Capturing || (state == State::Idle && bins != lastBins) || preview == GhostVerbAudioProcessor::PreviewKind::Selection || preview == GhostVerbAudioProcessor::PreviewKind::Result || preview != lastPreview)
            dirty = true;
        lastBins = bins; lastPreview = preview;

        if (out != result) { result = out; swellShown = 0.0f; dirty = true; }
        dirty |= ease (swellShown, result != nullptr ? 1.0f : 0.0f, dt, 6.0f);
        const bool stale = proc.isResultStale();
        dirty |= ease (staleShown, stale ? 1.0f : 0.0f, dt, 10.0f);
        if (rendering) { scan = std::fmod (scan + dt * 1.1f, 1.0f); dirty = true; }
        if (rendering != wasRendering) { wasRendering = rendering; dirty = true; }

        // make room on the left when the swell starts before the recording does (never while a marker is being dragged)
        if (drag == Drag::none)
        {
            const float target = (float) wantedLead();
            if (std::abs (target - lead) > 1.0f) { lead += (target - lead) * (1.0f - std::exp (-10.0f * dt)); dirty = true; }
            else lead = target;
        }
        if (dirty) repaint();
    }

    /** Jumps to the end of every animation (first paint). */
    void settle() { tick (10.0f); lead = (float) wantedLead(); }

    void paint (juce::Graphics& g) override
    {
        theme::panel (g, getLocalBounds().toFloat(), theme::well);
        const auto in = inner();
        const auto snap = proc.capture.getSnapshot();
        const bool capturing = proc.capture.getState() == AudioCaptureEngine::State::Capturing;
        const float mid = in.getCentreY();

        if (snap.numSamples <= 0)
        {
            drawLiveInput (g, proc.preChop.feed, in.reduced (0.0f, 14.0f), capturing ? theme::alarm : theme::violet.withAlpha (0.30f), 6.0);
            g.setColour (theme::bone);
            g.setFont (fonts->display (21.0f, 0.04f));
            g.drawText (capturing ? "ROLLING" : "RECORD A WORD", in.translated (0.0f, -11.0f), juce::Justification::centred);
            g.setColour (theme::ash);
            g.setFont (fonts->label (16.0f, 0.03f));
            g.drawText (capturing ? "Play the vocal in your DAW" : "Press CAPTURE and play the vocal. The swell will land on its attack.", in.translated (0.0f, 14.0f), juce::Justification::centred);
            return;
        }

        updateColumns (snap, capturing, in);

        int a = 0, b = 0;
        proc.getSelection (a, b);
        const bool showSel = ! capturing && b > a;
        const float xa = toX ((double) a, in), xb = toX ((double) b, in);
        if (showSel)
        {
            g.setColour (theme::bone.withAlpha (0.055f));
            g.fillRect (juce::Rectangle<float> (xa, in.getY(), xb - xa, in.getHeight()));
        }
        g.setColour (theme::seam);
        g.fillRect (in.getX(), mid - 0.5f, in.getWidth(), 1.0f);

        for (size_t c = 0; c < columns.size(); ++c)
        {
            if (columns[c] < 0.0f) continue;
            const float x = in.getX() + (float) c * pitch;
            const bool inside = showSel && x >= xa - 1.0f && x < xb;
            const float h = juce::jmax (1.0f, juce::jmin (1.0f, columns[c] * gain) * in.getHeight() * 0.86f);
            g.setColour (capturing ? theme::alarm : (inside ? theme::bone : theme::ash.withAlpha (0.42f)));
            g.fillRect (x, mid - h * 0.5f, pitch - 1.5f, h);
        }

        if (showSel) drawSwell (g, in, xa);

        if (capturing) { g.setColour (theme::bone); g.fillRect (toX ((double) snap.numSamples, in), in.getY(), 1.5f, in.getHeight()); }

        if (showSel)
        {
            marker (g, xa, in, "ATTACK", theme::violet.brighter (0.25f), true);
            marker (g, xb, in, "END", theme::bone, false);
            if (proc.getPreviewKind() == GhostVerbAudioProcessor::PreviewKind::Selection) playhead (g, xa + (xb - xa) * proc.getPreviewPosition(), in);
        }

        if (wasRendering)
        {
            const float x = xa - (xa - in.getX()) * scan;                // the render runs backwards, like the effect
            g.setGradientFill (juce::ColourGradient (theme::violet.withAlpha (0.55f), x, 0.0f, theme::violet.withAlpha (0.0f), x + 90.0f, 0.0f, false));
            g.fillRect (juce::Rectangle<float> (x, in.getY(), juce::jmin (90.0f, juce::jmax (0.0f, xa - x)), in.getHeight()));
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! canEdit()) return;
        const auto in = inner();
        int a, b;
        proc.getSelection (a, b);
        const float xa = toX (a, in), xb = toX (b, in), x = (float) e.x;

        if (std::abs (x - xa) <= 9.0f)       drag = Drag::start;
        else if (std::abs (x - xb) <= 9.0f)  drag = Drag::end;
        else if (x > xa && x < xb)           drag = Drag::both;
        else                                 drag = std::abs (x - xa) < std::abs (x - xb) ? Drag::start : Drag::end;
        grab = toSample (x, in) - a;
        mouseDrag (e);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! canEdit() || drag == Drag::none) return;
        const int num = proc.capture.getNumCaptured();
        const int minLen = juce::jmin (num, (int) (0.05 * proc.capture.getSampleRate()) + 1);
        const int pos = toSample ((float) e.x, inner());
        int a, b;
        proc.getSelection (a, b);
        switch (drag)
        {
            case Drag::start: a = juce::jlimit (0, juce::jmax (0, b - minLen), pos); break;
            case Drag::end:   b = juce::jlimit (juce::jmin (num, a + minLen), num, pos); break;
            case Drag::both:  { const int len = b - a; a = juce::jlimit (0, juce::jmax (0, num - len), pos - grab); b = a + len; break; }
            case Drag::none:  break;
        }
        proc.setSelection (a, b);
        repaint();
    }

    void mouseUp (const juce::MouseEvent&) override { drag = Drag::none; }

    void mouseMove (const juce::MouseEvent& e) override
    {
        if (! canEdit()) { setMouseCursor (juce::MouseCursor::NormalCursor); return; }
        int a, b;
        proc.getSelection (a, b);
        const float x = (float) e.x;
        const bool edge = std::abs (x - toX (a, inner())) <= 9.0f || std::abs (x - toX (b, inner())) <= 9.0f;
        setMouseCursor (edge ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::DraggingHandCursor);
    }

private:
    enum class Drag { none, start, end, both };
    static constexpr float pitch = 4.0f;

    juce::Rectangle<float> inner() const { return getLocalBounds().toFloat().reduced (14.0f, 10.0f); }
    bool canEdit() const { return proc.capture.getState() == AudioCaptureEngine::State::Ready && proc.capture.getNumCaptured() > 0; }

    /** The result only has a place on this timeline while the recording it was made from is still here. */
    bool resultBelongsHere() const { return result != nullptr && result->captureSerial == proc.capture.getSerial(); }

    double wantedLead() const
    {
        if (! resultBelongsHere() || proc.capture.getState() == AudioCaptureEngine::State::Capturing) return 0.0;
        int a, b;
        proc.getSelection (a, b);
        return (double) juce::jmax (0, result->audio.getNumSamples() - a) * 1.02;
    }

    double span() const
    {
        const bool capturing = proc.capture.getState() == AudioCaptureEngine::State::Capturing;
        return (double) juce::jmax (1, capturing ? proc.capture.getCapacity() : proc.capture.getNumCaptured()) + (double) lead;
    }
    float toX (double sample, juce::Rectangle<float> in) const { return in.getX() + (float) ((sample + (double) lead) / span()) * in.getWidth(); }
    int toSample (float x, juce::Rectangle<float> in) const
    {
        return juce::jlimit (0, proc.capture.getNumCaptured(), (int) std::lround ((double) ((x - in.getX()) / in.getWidth()) * span() - (double) lead));
    }

    /** Peaks per column; recomputed only when the audio or the zoom changed. */
    void updateColumns (const CaptureSnapshot& snap, bool capturing, juce::Rectangle<float> in)
    {
        const size_t count = (size_t) (in.getWidth() / pitch);
        if (count == columns.size() && snap.serial == colSerial && snap.numSamples == colNum && span() == colSpan) return;

        columns.assign (count, -1.0f);
        colSerial = snap.serial; colNum = snap.numSamples; colSpan = span();
        const float *l = snap.channel (0), *r = snap.channel (1);
        float top = 0.0f;
        for (size_t c = 0; c < count; ++c)
        {
            const auto s0 = (int) ((double) c / (double) count * colSpan - (double) lead);
            const auto s1 = (int) ((double) (c + 1) / (double) count * colSpan - (double) lead);
            if (s1 <= 0 || s0 >= snap.numSamples) continue;
            const int step = juce::jmax (1, (s1 - s0) / 160);
            float peak = 0.0f;
            for (int i = juce::jmax (0, s0); i < juce::jmin (snap.numSamples, s1); i += step) peak = juce::jmax (peak, std::abs (l[i]), std::abs (r[i]));
            columns[c] = peak;
            top = juce::jmax (top, peak);
        }
        gain = capturing ? 1.0f : (top > 0.001f ? juce::jmin (16.0f, 1.0f / top) : 1.0f);
    }

    void drawSwell (juce::Graphics& g, juce::Rectangle<float> in, float xa)
    {
        if (! resultBelongsHere() || swellShown <= 0.0f) return;
        const int len = result->audio.getNumSamples();
        const float x0 = toX ((double) (proc.capture.getNumCaptured() > 0 ? attack() - len : 0), in);
        const float width = xa - x0;
        if (width < 2.0f) return;

        if (swellPeaks.empty() || swellOwner != result.get())
        {
            swellOwner = result.get();
            swellPeaks.assign (256, 0.0f);
            for (size_t k = 0; k < swellPeaks.size(); ++k)
            {
                const int s0 = (int) ((double) k / (double) swellPeaks.size() * len), s1 = (int) ((double) (k + 1) / (double) swellPeaks.size() * len);
                swellPeaks[k] = result->audio.getMagnitude (s0, juce::jmax (1, s1 - s0));
            }
            const float top = juce::jmax (1.0e-4f, *std::max_element (swellPeaks.begin(), swellPeaks.end()));
            for (auto& v : swellPeaks) v /= top;
        }

        // solid shape growing into the attack; it fades to an outline when the controls no longer match it
        juce::Path top, shape;
        const float mid = in.getCentreY(), half = in.getHeight() * 0.44f * swellShown;
        const int n = (int) swellPeaks.size();
        shape.startNewSubPath (x0, mid);
        for (int k = 0; k < n; ++k)
        {
            float v = 0.0f;                                              // light smoothing: the envelope matters here, not every peak
            int c = 0;
            for (int j = juce::jmax (0, k - 2); j <= juce::jmin (n - 1, k + 2); ++j, ++c) v += swellPeaks[(size_t) j];
            shape.lineTo (x0 + width * ((float) k + 0.5f) / (float) n, mid - half * v / (float) c);
        }
        for (int k = n; --k >= 0;)
        {
            float v = 0.0f;
            int c = 0;
            for (int j = juce::jmax (0, k - 2); j <= juce::jmin (n - 1, k + 2); ++j, ++c) v += swellPeaks[(size_t) j];
            shape.lineTo (x0 + width * ((float) k + 0.5f) / (float) n, mid + half * v / (float) c);
        }
        shape.closeSubPath();

        const float solid = 1.0f - 0.75f * staleShown;
        g.setGradientFill (juce::ColourGradient (theme::violet.withAlpha (0.10f * solid), x0, 0.0f, theme::violet.withAlpha (0.78f * solid), xa, 0.0f, false));
        g.fillPath (shape);
        g.setColour (theme::violet.brighter (0.3f).withAlpha (0.5f + 0.4f * solid));
        g.strokePath (shape, juce::PathStrokeType (1.2f));

        g.setColour (theme::violet.brighter (0.6f));
        g.setFont (fonts->label (14.0f, 0.08f));
        g.drawText (staleShown > 0.5f ? "OLD SWELL - GENERATE AGAIN" : "SWELL  " + juce::String ((double) len / result->sampleRate, 2) + " s",
                    juce::Rectangle<float> (juce::jmax (x0, in.getX()) + 4.0f, in.getBottom() - 17.0f, 260.0f, 16.0f), juce::Justification::centredLeft);

        if (proc.getPreviewKind() == GhostVerbAudioProcessor::PreviewKind::Result) playhead (g, x0 + width * proc.getPreviewPosition(), in);
    }

    int attack() const { int a, b; proc.getSelection (a, b); return a; }

    static void playhead (juce::Graphics& g, float x, juce::Rectangle<float> in)
    {
        g.setGradientFill (juce::ColourGradient (theme::bone.withAlpha (0.0f), x - 46.0f, 0.0f, theme::bone.withAlpha (0.28f), x, 0.0f, false));
        g.fillRect (juce::Rectangle<float> (x - 46.0f, in.getY(), 46.0f, in.getHeight()).getIntersection (in));
        g.setColour (theme::bone);
        g.fillRect (x - 1.0f, in.getY(), 2.0f, in.getHeight());
    }

    void marker (juce::Graphics& g, float x, juce::Rectangle<float> in, const char* text, juce::Colour c, bool attackSide) const
    {
        g.setColour (c);
        g.fillRect (x - 1.0f, in.getY(), 2.0f, in.getHeight());
        const float w = attackSide ? 58.0f : 38.0f;
        const juce::Rectangle<float> flag (attackSide ? x : x - w, in.getY(), w, 18.0f);
        g.fillPath (theme::cutRect (flag, 5.0f));
        g.setColour (theme::ink);
        g.setFont (fonts->value (14.0f, 0.05f));
        g.drawText (text, flag, juce::Justification::centred);
        g.setColour (c);
        g.fillPath (theme::cutRect ({ x - 5.0f, in.getBottom() - 14.0f, 10.0f, 14.0f }, 3.0f));
    }

    juce::SharedResourcePointer<theme::Fonts> fonts;
    GhostVerbAudioProcessor& proc;
    std::shared_ptr<const AudioRenderer::Output> result;
    std::vector<float> columns, swellPeaks;
    const void* swellOwner = nullptr;
    int colSerial = -1, colNum = -1, grab = 0;
    double colSpan = 0.0;
    float lead = 0.0f, gain = 1.0f, swellShown = 0.0f, staleShown = 0.0f, scan = 0.0f;
    bool wasRendering = false;
    Drag drag = Drag::none;
    AudioCaptureEngine::State lastState = AudioCaptureEngine::State::Idle;
    GhostVerbAudioProcessor::PreviewKind lastPreview = GhostVerbAudioProcessor::PreviewKind::None;
    std::int64_t lastBins = 0;
};

//==============================================================================
/** Drag the generated WAV straight into the DAW. */
class DragZone : public juce::Component, public juce::SettableTooltipClient, public Animated
{
public:
    std::function<juce::File (juce::String&)> getFile;
    std::function<void (const juce::String&)> onProblem;

    DragZone (juce::Colour colour, juce::String readyText, juce::String emptyText)
        : accent (colour), textReady (std::move (readyText)), textEmpty (std::move (emptyText)) {}

    void setReady (bool r) { if (r != ready) { ready = r; repaint(); } }

    void tick (float dt) override
    {
        const bool moving = ease (shown, ready ? 1.0f : 0.0f, dt, 10.0f) | ease (hover, ready && isMouseOver() ? 1.0f : 0.0f, dt, 14.0f);
        if (ready && hover > 0.0f) phase = std::fmod (phase + dt * 26.0f, 14.0f);
        if (moving || hover > 0.0f) repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat().reduced (1.0f);
        const auto shape = theme::cutRect (r, 7.0f);
        const auto c = theme::seam.brighter (0.3f).interpolatedWith (accent, shown);
        g.setColour (accent.withAlpha (0.10f * shown + 0.16f * hover));
        g.fillPath (shape);

        juce::Path dashed;
        const float dashes[] = { 8.0f, 6.0f };
        juce::PathStrokeType stroke (1.4f);
        stroke.createDashedStroke (dashed, shape, dashes, 2);
        g.setColour (c);
        g.fillPath (dashed);

        g.setColour (theme::ash.withAlpha (0.6f).interpolatedWith (theme::bone, shown));
        g.setFont (fonts->value (16.0f, 0.06f));
        g.drawText (ready ? textReady : textEmpty, getLocalBounds().withTrimmedLeft (18), juce::Justification::centred);

        // three chevrons that run while hovering
        for (int i = 0; i < 3; ++i)
        {
            const float x = r.getX() + 14.0f + (float) i * 7.0f, y = r.getCentreY();
            const float glow = hover * (0.5f + 0.5f * std::sin ((phase / 14.0f - (float) i / 3.0f) * juce::MathConstants<float>::twoPi));
            juce::Path p;
            p.startNewSubPath (x, y - 5.0f); p.lineTo (x + 5.0f, y); p.lineTo (x, y + 5.0f);
            g.setColour (c.interpolatedWith (theme::bone, glow));
            g.strokePath (p, juce::PathStrokeType (1.8f));
        }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (e.getDistanceFromDragStart() < 6 || dragging) return;
        juce::String error;
        const auto file = getFile ? getFile (error) : juce::File();
        dragging = true;                                                 // also after a failure: report it once per gesture
        if (! file.existsAsFile()) { if (onProblem) onProblem (error.isNotEmpty() ? error : "Generate first"); return; }
        juce::DragAndDropContainer::performExternalDragDropOfFiles ({ file.getFullPathName() }, false, this,
            [safe = SafePointer<DragZone> (this)] { if (safe != nullptr) safe->dragging = false; });
    }
    void mouseUp (const juce::MouseEvent&) override   { dragging = false; }
    void mouseMove (const juce::MouseEvent&) override { setMouseCursor (ready ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor); }

private:
    juce::SharedResourcePointer<theme::Fonts> fonts;
    juce::Colour accent;
    juce::String textReady, textEmpty;
    bool ready = false, dragging = false;
    float shown = 0.0f, hover = 0.0f, phase = 0.0f;
};
} // namespace gv
