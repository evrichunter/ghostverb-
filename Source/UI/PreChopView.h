#pragma once

#include "ReverseView.h"

namespace gv
{
//==============================================================================
/** The PRE-CHOP idea in one picture: vocal on the right, the piece that is captured from it, and its copies lined up
    before it. Time runs left to right at one scale, so what is drawn is exactly what is heard. */
class ChopTimeline : public juce::Component, public Animated
{
public:
    explicit ChopTimeline (GhostVerbAudioProcessor& p) : proc (p) {}

    void tick (float dt) override
    {
        const auto& feed = proc.preChop.feed;
        const bool on = isOn();
        const auto pattern = proc.getPreChopPattern();
        const double sr = rate();
        const bool ready = proc.hasChops(), auditioning = proc.getPreviewKind() == GhostVerbAudioProcessor::PreviewKind::Chops;
        bool dirty = ease (power, on || auditioning ? 1.0f : (ready ? 0.7f : 0.0f), dt, 9.0f);
        if (ready != wordReady) { wordReady = ready; dirty = true; }

        const auto bins = feed.getBinsWritten();
        idleTime = bins != lastBins ? 0.0f : juce::jmin (10.0f, idleTime + dt);
        const bool running = idleTime < 0.35f;
        if (bins != lastBins && on) dirty = true;
        lastBins = bins;

        // ---- which vocal is on screen: the one being played, else the next one in the delay, else the last one heard
        const auto out = feed.getOutputPosition();
        const auto written = feed.getTriggersWritten();
        if (written < shownIndex) { shownIndex = 0; lastShapeEnd = 0; proc.selectWord (-1); }  // the engine was prepared again
        std::int64_t pick = written;
        for (auto i = juce::jmax<std::int64_t> (1, written - LiveFeed::numTriggers + 4); i <= written; ++i)
            if (feed.getTrigger (i - 1).onset + (std::int64_t) (0.35 * sr) > out) { pick = i; break; }

        if (pick > 0 && pick != shownIndex)
        {
            shownIndex = pick;
            current = feed.getTrigger (pick - 1);
            proc.selectWord (current.onset);
            clone = 0.0f;
            dirty = true;
        }
        if (shownIndex > 0 && current.onset + (std::int64_t) (0.6 * sr) > lastShapeEnd) loadShape (sr);

        dirty |= ease (clone, 1.0f, dt, 7.0f);

        const float span = (float) (juce::jmax (pattern.preRoll, pattern.step * 2) / sr) * 1.07f;
        dirty |= ease (spanSeconds, span, dt, 12.0f);

        // ---- what is it doing?
        const auto playing = shownIndex > 0 ? current.pattern : pattern;
        double t = (double) (out - current.onset) / sr;                  // seconds relative to the vocal
        Stage next = Stage::off;
        activeChop = -1;
        if (on)
        {
            next = running ? Stage::listening : Stage::paused;
            if (shownIndex > 0 && running && proc.getLatencySamples() > 0)
            {
                if (t < -(double) playing.preRoll / sr)      next = Stage::loaded;
                else if (t < 0.0)
                {
                    next = Stage::chopping;
                    activeChop = juce::jlimit (0, playing.count - 1, (int) ((t * sr + playing.preRoll) / playing.step));
                }
                else if (t < 0.35)                           next = Stage::vocal;
            }
        }
        if (auditioning)                                                 // PREVIEW: same picture, driven by the preview player
        {
            const auto n = pattern.preRoll + (int) std::ceil (PreChopEngine::wordSeconds * sr);
            t = ((double) proc.getPreviewPosition() * n - pattern.preRoll) / sr;
            activeChop = juce::jlimit (0, pattern.count - 1, (int) ((t * sr + pattern.preRoll) / pattern.step));
            next = t < 0.0 ? Stage::chopping : Stage::vocal;
            dirty = true;
        }
        if (auditioning != audition) { audition = auditioning; dirty = true; }
        if (next != stage) { stage = next; dirty = true; }
        playTime = t;

        if (! samePattern (pattern, drawn) || proc.getLookaheadSeconds() != drawnLookahead) { drawn = pattern; drawnLookahead = proc.getLookaheadSeconds(); dirty = true; }
        if (dirty) repaint();
    }

    void settle() { for (int i = 0; i < 4; ++i) tick (10.0f); }

    void paint (juce::Graphics& g) override
    {
        const auto full = getLocalBounds().toFloat();
        theme::panel (g, full, theme::well, theme::seam.interpolatedWith (theme::acid, 0.55f * power * (stage == Stage::chopping ? 1.0f : 0.25f)));

        const double sr = rate();
        const bool playing = stage == Stage::chopping || stage == Stage::vocal || stage == Stage::loaded;
        const auto pattern = playing && stage != Stage::loaded && ! audition ? current.pattern : drawn;
        const int maxOffset = isOn() && ! audition ? (int) std::ceil (proc.getLookaheadSeconds() * sr) : std::numeric_limits<int>::max();   // a WAV has no lookahead

        const auto lane = juce::Rectangle<float> (full.getX() + 16.0f, full.getY() + 50.0f, full.getWidth() - 32.0f, full.getHeight() - 78.0f);
        const float xVocal = lane.getX() + lane.getWidth() * 0.70f;
        const float pxPerSecond = (xVocal - lane.getX()) / juce::jmax (0.02f, spanSeconds);
        const auto toX = [&] (double samplesFromVocal) { return xVocal + (float) (samplesFromVocal / sr) * pxPerSecond; };
        const auto acid = theme::ash.withAlpha (0.55f).interpolatedWith (theme::acid, power);
        const float mid = lane.getCentreY(), amp = lane.getHeight() * 0.46f;

        // ---- grid: one line per RATE step, counted back from the vocal
        for (int k = 0; k <= 64; ++k)
        {
            const float x = toX (-(double) k * pattern.step);
            if (x < lane.getX() - 1.0f) break;
            g.setColour (theme::seam.withAlpha (k == 0 ? 0.0f : 0.8f));
            g.fillRect (x, lane.getY() - 4.0f, 1.0f, lane.getHeight() + 8.0f);
        }
        g.setColour (theme::seam);
        g.fillRect (lane.getX(), mid - 0.5f, lane.getWidth(), 1.0f);

        // ---- the vocal (bone) with the captured piece in acid
        const float captureW = (float) (pattern.length / sr) * pxPerSecond;
        g.setColour (acid.withAlpha (0.13f * (0.4f + 0.6f * power)));
        g.fillRect (juce::Rectangle<float> (xVocal, lane.getY(), captureW, lane.getHeight()).getIntersection (lane.expanded (1.0f)));
        drawShape (g, xVocal, lane.getRight(), xVocal, pxPerSecond, mid, amp, 1.0e9f,
                   [&] (float x) { return x < xVocal + captureW ? acid : theme::bone.withAlpha (shownIndex > 0 ? 0.92f : 0.45f); });

        // ---- wiring: the captured piece feeds every repetition
        const float railY = lane.getY() - 13.0f;
        const float railEnd = xVocal + captureW * 0.5f;
        float railStart = railEnd;
        int dropped = 0;
        for (int k = 0; k < pattern.count; ++k)
        {
            if (pattern.offset (k) <= 0) continue;
            const bool ok = pattern.plays (k, maxOffset);
            if (! ok) ++dropped;
            else if (playing && ! audition && stage != Stage::loaded && ! pattern.plays (k, current.maxOffset)) continue;   // the previous word was too close
            const float x0 = toX (-(double) pattern.offset (k)), w = (float) (pattern.lengthOf (k) / sr) * pxPerSecond;
            const auto box = juce::Rectangle<float> (x0, lane.getY(), juce::jmax (2.0f, w - 1.0f), lane.getHeight());

            if (! ok)
            {
                g.setColour (theme::alarm.withAlpha (0.55f));
                const float dash[] = { 4.0f, 4.0f };
                for (float y : { box.getY(), box.getBottom() }) g.drawDashedLine ({ box.getX(), y, box.getRight(), y }, dash, 2, 1.0f);
                for (float x : { box.getX(), box.getRight() })  g.drawDashedLine ({ x, box.getY(), x, box.getBottom() }, dash, 2, 1.0f);
                continue;
            }

            // new capture: the copies fly out of the vocal one after another, nearest first
            const float order = (float) (pattern.count - 1 - k) / (float) juce::jmax (1, pattern.count);
            const float arrive = stage == Stage::chopping || stage == Stage::vocal ? 1.0f : juce::jlimit (0.0f, 1.0f, (clone - order * 0.6f) / 0.4f);
            const float slide = (1.0f - arrive) * (xVocal - x0);
            const auto b = box.translated (slide, 0.0f);

            const double since = playTime + (double) pattern.offset (k) / sr;             // seconds since this chop started
            const bool sounding = playing && stage != Stage::loaded && since >= 0.0 && since <= pattern.lengthOf (k) / sr;
            const float glow = sounding ? 1.0f : (playing && since > 0.0 ? (float) std::exp (-(since - pattern.lengthOf (k) / sr) * 7.0) : 0.0f);

            g.setColour (acid.withAlpha ((0.10f + 0.55f * glow) * (0.25f + 0.75f * arrive)));
            g.fillRect (b);
            drawShape (g, b.getX(), b.getRight(), b.getX(), pxPerSecond, mid, amp, w,
                       [&] (float) { return (glow > 0.4f ? theme::ink : acid).withMultipliedAlpha (0.3f + 0.7f * arrive); });
            g.setColour (acid.withMultipliedAlpha (0.5f + 0.5f * glow));
            g.fillRect (b.getX(), b.getY(), 2.0f, b.getHeight());

            const float cx = b.getX() + 1.0f;
            railStart = juce::jmin (railStart, cx);
            g.setColour (acid.withMultipliedAlpha (0.45f + 0.55f * glow));
            g.fillRect (cx - 0.5f, railY, 1.0f, lane.getY() - railY);
            const float s = 3.0f + 2.5f * glow;
            g.fillEllipse (cx - s, railY - s, 2.0f * s, 2.0f * s);
        }
        if (railStart < railEnd)
        {
            g.setColour (acid.withMultipliedAlpha (0.45f));
            g.fillRect (railStart, railY - 0.5f, railEnd - railStart, 1.0f);
            g.fillRect (railEnd - 0.5f, railY, 1.0f, lane.getY() - railY);
        }

        // ---- the moment the original comes in
        const float hit = stage == Stage::vocal ? (float) std::exp (-playTime * 6.0) : 0.0f;
        if (hit > 0.01f)
        {
            g.setGradientFill (juce::ColourGradient (theme::bone.withAlpha (0.45f * hit), xVocal, 0.0f, theme::bone.withAlpha (0.0f), xVocal + 130.0f, 0.0f, false));
            g.fillRect (xVocal, lane.getY(), 130.0f, lane.getHeight());
        }
        g.setColour (theme::bone);
        g.fillRect (xVocal - 1.25f, lane.getY() - 4.0f, 2.5f, lane.getHeight() + 8.0f);

        // ---- playhead
        if (playing && stage != Stage::loaded)
        {
            const float x = toX (playTime * sr);
            if (x >= lane.getX() && x <= lane.getRight()) { g.setColour (theme::bone.withAlpha (0.9f)); g.fillRect (x - 0.75f, lane.getY() - 4.0f, 1.5f, lane.getHeight() + 8.0f); }
        }

        // ---- words
        const float footY = lane.getBottom() + 6.0f;
        g.setFont (fonts->label (14.0f, 0.04f));
        g.setColour (theme::bone);
        g.drawText ("0  ORIGINAL VOCAL", juce::Rectangle<float> (xVocal, footY, 200.0f, 16.0f), juce::Justification::centredLeft);
        g.setColour (theme::ash);
        const float xStart = juce::jmax (lane.getX(), toX (-(double) pattern.preRoll));
        g.drawText ("-" + juce::String (juce::roundToInt (1000.0 * pattern.preRoll / sr)) + " ms", juce::Rectangle<float> (xStart, footY, 90.0f, 16.0f), juce::Justification::centredLeft);
        g.setColour (acid);
        g.drawText ("CAPTURED " + juce::String (juce::roundToInt (1000.0 * pattern.length / sr)) + " ms",
                    juce::Rectangle<float> (railEnd + 8.0f, railY - 8.0f, 200.0f, 16.0f), juce::Justification::centredLeft);

        drawStatus (g, full, pattern, dropped);
    }

private:
    enum class Stage { off, paused, listening, loaded, chopping, vocal };

    bool isOn() const   { return proc.apvts.getRawParameterValue (ids::pcOn)->load() > 0.5f; }
    double rate() const { return proc.getRate(); }
    static bool samePattern (const PreChopPattern& a, const PreChopPattern& b) { return a.count == b.count && a.step == b.step && a.preRoll == b.preRoll && a.length == b.length; }

    void loadShape (double sr)
    {
        const auto& feed = proc.preChop.feed;
        const int spb = feed.getSamplesPerBin();
        const auto first = current.onset / spb;
        float top = 0.0f;
        for (size_t i = 0; i < shape.size(); ++i) { shape[i] = feed.getBin (first + (std::int64_t) i); top = juce::jmax (top, shape[i]); }
        if (top > 1.0e-4f) for (auto& v : shape) v /= top;
        const auto have = feed.getBinsWritten() * spb;
        lastShapeEnd = have >= current.onset + (std::int64_t) (0.6 * sr) ? current.onset + (std::int64_t) (0.6 * sr) : 0;   // keep refreshing until complete
    }

    /** Level of the vocal, `seconds` after its start: the real one, or a plain silhouette before anything was heard. */
    float level (double seconds) const
    {
        if (seconds < 0.0) return 0.0f;
        if (shownIndex > 0)
        {
            const auto i = (size_t) (seconds * 1000.0);
            return i < shape.size() ? shape[i] : 0.0f;
        }
        const double burst = std::exp (-seconds * 110.0), body = (1.0 - std::exp (-seconds * 30.0)) * std::exp (-seconds * 3.2);
        return (float) juce::jlimit (0.0, 1.0, 0.6 * burst + 1.05 * body);
    }

    template <typename ColourAt>
    void drawShape (juce::Graphics& g, float from, float to, float zero, float pxPerSecond, float mid, float amp, float limitPx, ColourAt&& colourAt) const
    {
        constexpr float pitch = 3.0f;
        for (float x = from + 3.0f; x + 1.5f < to && x - zero < limitPx - 1.0f; x += pitch)
        {
            const double t0 = (double) (x - zero) / pxPerSecond, t1 = (double) (x + pitch - zero) / pxPerSecond;
            float v = 0.0f;
            for (double t = t0; t < t1 + 0.0005; t += 0.001) v = juce::jmax (v, level (t));
            const float h = juce::jmax (1.0f, v * amp * 2.0f);
            g.setColour (colourAt (x));
            g.fillRect (x, mid - h * 0.5f, 1.8f, h);
        }
    }

    void drawStatus (juce::Graphics& g, juce::Rectangle<float> full, const PreChopPattern& pattern, int dropped) const
    {
        juce::String title, detail;
        auto colour = theme::acid;
        switch (stage)
        {
            case Stage::off:       title = wordReady ? "WORD READY" : "LIVE OFF"; detail = wordReady ? "Drag the chops to your track, or switch on LIVE" : "Play the vocal to capture a word"; if (! wordReady) colour = theme::ash; break;
            case Stage::paused:    title = "ARMED"; detail = "Press play in your DAW"; break;
            case Stage::listening: title = "LISTENING"; detail = "Waiting for the next word"; break;
            case Stage::loaded:    title = "LOADED"; detail = "Word found, chops in place"; break;
            case Stage::chopping:  title = "CHOP " + juce::String (activeChop + 1) + "/" + juce::String (pattern.count); break;
            case Stage::vocal:     title = "VOCAL"; colour = theme::bone; break;
        }
        const auto row = full.reduced (16.0f, 8.0f).removeFromTop (20.0f);
        g.setColour (colour);
        g.fillRect (row.getX(), row.getCentreY() - 4.0f, 8.0f, 8.0f);
        g.setFont (fonts->display (14.0f, 0.05f));
        g.drawText (title, row.withTrimmedLeft (16.0f), juce::Justification::centredLeft);
        g.setColour (theme::ash);
        g.setFont (fonts->label (15.0f, 0.02f));
        g.drawText (detail, row.withTrimmedLeft (140.0f), juce::Justification::centredLeft);

        if (dropped > 0)
        {
            g.setColour (theme::alarm);
            g.drawText (juce::String (dropped) + (dropped == 1 ? " chop does" : " chops do") + " not fit: raise LOOKAHEAD", row, juce::Justification::centredRight);
        }
    }

    juce::SharedResourcePointer<theme::Fonts> fonts;
    GhostVerbAudioProcessor& proc;
    LiveFeed::Trigger current;
    std::array<float, 600> shape {};                                     // 1 ms per value
    PreChopPattern drawn;
    double drawnLookahead = 0.0, playTime = 0.0;
    std::int64_t lastBins = 0, shownIndex = 0, lastShapeEnd = 0;
    float power = 0.0f, clone = 1.0f, spanSeconds = 0.5f, idleTime = 10.0f;
    int activeChop = -1;
    Stage stage = Stage::off;
    bool wordReady = false, audition = false;
};

//==============================================================================
/** Input level over the last seconds in dB, with the THRESHOLD on top (drag it) and a mark on every detected word. */
class DetectorStrip : public juce::Component, public juce::SettableTooltipClient, public Animated
{
public:
    explicit DetectorStrip (GhostVerbAudioProcessor& p)
        : proc (p), threshold (*p.apvts.getParameter (ids::pcThreshold), [this] (float v) { thresholdDb = v; repaint(); })
    {
        threshold.sendInitialUpdate();
        setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
        setTooltip ("Input level. Drag the line to set THRESHOLD: words must rise above it.");
    }

    void tick (float) override
    {
        const auto b = proc.preChop.feed.getBinsWritten();
        const bool on = proc.apvts.getRawParameterValue (ids::pcOn)->load() > 0.5f;
        if (b != lastBins || on != lastOn) { lastBins = b; lastOn = on; repaint(); }
    }

    void paint (juce::Graphics& g) override
    {
        theme::panel (g, getLocalBounds().toFloat(), theme::well);
        const auto r = inner();
        const auto& feed = proc.preChop.feed;
        const auto accent = lastOn ? theme::acid : theme::ash;

        constexpr float pitch = 3.0f;
        constexpr int group = 14;                                        // ms per column
        const int columns = (int) (r.getWidth() / pitch);
        const auto last = feed.getBinsWritten() / group;
        const float yThr = toY (thresholdDb, r);
        for (int c = 0; c < columns; ++c)
        {
            float peak = 0.0f;
            for (int k = 0; k < group; ++k) peak = juce::jmax (peak, feed.getBin ((last - columns + c) * group + k));
            const float y = toY (juce::Decibels::gainToDecibels (peak, -60.0f), r);
            const float x = r.getX() + (float) c * pitch;
            g.setColour (theme::ash.withAlpha (0.38f));
            g.fillRect (x, juce::jmax (y, yThr), 1.8f, r.getBottom() - juce::jmax (y, yThr));
            if (y < yThr) { g.setColour (theme::bone.withAlpha (0.85f)); g.fillRect (x, y, 1.8f, yThr - y); }
        }

        const auto n = feed.getTriggersWritten();
        for (auto i = juce::jmax<std::int64_t> (0, n - LiveFeed::numTriggers + 4); i < n; ++i)
        {
            const auto t = feed.getTrigger (i);
            const float x = r.getX() + (float) (t.onset / feed.getSamplesPerBin() / group - (last - columns)) * pitch;
            if (x < r.getX() || x > r.getRight()) continue;
            g.setColour (accent);
            g.fillRect (x, r.getY(), 1.5f, r.getHeight());
            juce::Path p;
            p.addTriangle (x - 4.0f, r.getY(), x + 5.5f, r.getY(), x + 0.75f, r.getY() + 7.0f);
            g.fillPath (p);
        }

        g.setColour (accent.withAlpha (isMouseOverOrDragging() ? 1.0f : 0.75f));
        g.fillRect (r.getX(), yThr - 0.75f, r.getWidth(), 1.5f);
        g.setFont (fonts->label (13.0f, 0.05f));
        const juce::Rectangle<float> tag (r.getX() + 2.0f, yThr > r.getCentreY() ? yThr - 16.0f : yThr + 2.0f, 120.0f, 14.0f);
        g.drawText ("THRESHOLD", tag, juce::Justification::centredLeft);
    }

    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override  { repaint(); }
    void mouseDown (const juce::MouseEvent& e) override { threshold.beginGesture(); mouseDrag (e); }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        const auto r = inner();
        threshold.setValueAsPartOfGesture (juce::jlimit (-60.0f, 0.0f, -60.0f * ((float) e.y - r.getY()) / r.getHeight()));
    }
    void mouseUp (const juce::MouseEvent&) override { threshold.endGesture(); }

private:
    juce::Rectangle<float> inner() const { return getLocalBounds().toFloat().reduced (14.0f, 6.0f); }
    static float toY (float db, juce::Rectangle<float> r) { return r.getY() + r.getHeight() * juce::jlimit (0.0f, 1.0f, -db / 60.0f); }

    juce::SharedResourcePointer<theme::Fonts> fonts;
    GhostVerbAudioProcessor& proc;
    float thresholdDb = -32.0f;
    std::int64_t lastBins = -1;
    bool lastOn = false;
    juce::ParameterAttachment threshold;
};

//==============================================================================
/** The big PRE-CHOP switch: a strip of chops that lights up in sequence when it turns on. */
class PowerButton : public juce::Component, public juce::SettableTooltipClient, public Animated
{
public:
    explicit PowerButton (GhostVerbAudioProcessor& p)
        : proc (p), attachment (*p.apvts.getParameter (ids::pcOn), [this] (float v) { on = v > 0.5f; repaint(); })
    {
        attachment.sendInitialUpdate();
        shown = on ? 1.0f : 0.0f;
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    void tick (float dt) override
    {
        if (ease (shown, on ? 1.0f : 0.0f, dt, 6.0f) | ease (hover, isMouseOver() ? 1.0f : 0.0f, dt, 14.0f)) repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        theme::panel (g, r, theme::steel.interpolatedWith (theme::acid, juce::jmin (1.0f, shown * 1.3f)).brighter (0.08f * hover),
                      theme::seam.brighter (0.2f).interpolatedWith (theme::acid, shown), 10.0f);
        const auto text = theme::bone.interpolatedWith (theme::ink, juce::jmin (1.0f, shown * 1.6f));

        for (int i = 0; i < 5; ++i)                                      // four chops and the word
        {
            const float lit = juce::jlimit (0.0f, 1.0f, shown * 5.0f - (float) i);
            const float w = i < 4 ? 7.0f : 32.0f, h = i < 4 ? 16.0f : 24.0f;
            g.setColour (text.withAlpha (0.25f + 0.75f * lit));
            g.fillRect (r.getCentreX() - 40.0f + (float) i * 12.0f, 27.0f - h * 0.5f, w, h);
        }
        g.setColour (text);
        g.setFont (fonts->display (17.0f, 0.03f));
        g.drawText (on ? "LIVE ON" : "LIVE OFF", r.withTop (42.0f).withHeight (24.0f), juce::Justification::centred);
    }

    void mouseDown (const juce::MouseEvent&) override { proc.setPreChopFromEditor (! on); }

private:
    juce::SharedResourcePointer<theme::Fonts> fonts;
    GhostVerbAudioProcessor& proc;
    bool on = false;
    float shown = 0.0f, hover = 0.0f;
    juce::ParameterAttachment attachment;
};
} // namespace gv
