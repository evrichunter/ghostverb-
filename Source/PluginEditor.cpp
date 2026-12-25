#include "PluginEditor.h"
#include "UI/PreChopView.h"
#include "UI/ReverseView.h"
#include "UI/Widgets.h"

namespace gv
{
namespace
{
    void setAccent (juce::Button& b, juce::Colour c) { b.getProperties().set ("accent", (juce::int64) c.getARGB()); }

    /** Messages that any part of the editor can show in the footer. */
    using Notify = std::function<void (const juce::String&, bool isError)>;
}

//==============================================================================
/** Module 1: capture -> swell. */
class ReversePage : public juce::Component, public Animated
{
public:
    ReversePage (GhostVerbAudioProcessor& p, Notify n)
        : proc (p), notify (std::move (n)), display (p),
          lengthSel (p.apvts, ids::length, { "1/4", "1/2", "1 BAR" }, theme::violet),
          size   (p.apvts, ids::size,   "SIZE",    theme::violet, "Room size and decay time"),
          tone   (p.apvts, ids::tone,   "TONE",    theme::violet, "Dark to bright"),
          lowCut (p.apvts, ids::lowCut, "LOW CUT", theme::violet, "Removes low end from the swell so it leaves room for kick and bass"),
          width  (p.apvts, ids::width,  "WIDTH",   theme::violet, "0 % mono, 100 % natural, 200 % wide"),
          output (p.apvts, ids::output, "OUTPUT",  theme::violet, "Level of the swell"),
          print (p.apvts, ids::pcPrint, "CHOPS IN WAV", theme::acid),
          dragZone (theme::violet.brighter (0.25f), "DRAG SWELL TO YOUR TRACK", "NOTHING TO DRAG YET")
    {
        for (auto* b : { &captureBtn, &stopBtn, &listenBtn, &generateBtn, &previewBtn, &exportBtn }) addAndMakeVisible (*b);
        for (auto* c : std::initializer_list<juce::Component*> { &display, &lengthSel, &size, &tone, &lowCut, &width, &output, &print, &dragZone }) addAndMakeVisible (*c);

        setAccent (captureBtn, theme::alarm);
        setAccent (generateBtn, theme::violet);

        captureBtn.onClick = [this] { if (! proc.startCapture()) notify ("Audio engine not ready: start playback", true); };
        stopBtn.onClick = [this] { proc.stopCapture(); };
        listenBtn.onClick = [this]
        {
            if (proc.getPreviewKind() == Kind::Selection) proc.stopPreview();
            else if (! proc.previewSelection()) notify ("Nothing to listen to", true);
        };
        generateBtn.onClick = [this] { const auto err = proc.generate(); if (err.isNotEmpty()) notify (err, true); };
        previewBtn.onClick = [this]
        {
            if (proc.getPreviewKind() == Kind::Result) proc.stopPreview();
            else if (! proc.previewResult()) notify ("The project sample rate changed: generate again", true);
        };
        exportBtn.onClick = [this] { exportWav(); };

        captureBtn.setTooltip ("Record the vocal that plays through this insert. Right-click: recording limit");
        captureBtn.addMouseListener (this, false);
        lengthSel.setTooltip ("Length of the swell, in bars at the project tempo");
        print.setTooltip ("Also writes the PRE-CHOP repetitions into the WAV, right before the attack");

        dragZone.getFile = [this] (juce::String& err) { return proc.getFileForDrag (err); };
        dragZone.onProblem = [this] (const juce::String& m) { notify (m, true); };
        dragZone.setTooltip ("Place the END of the clip on the attack of the word. The file is kept in Documents/SPOILER");
    }

    void resized() override
    {
        display.setBounds (20, 12, 960, 208);

        captureBtn.setBounds (20, 230, 124, 34);
        stopBtn.setBounds (152, 230, 84, 34);
        listenBtn.setBounds (244, 230, 116, 34);

        lengthSel.setBounds (36, 314, 200, 34);
        Knob* knobs[] = { &size, &tone, &lowCut, &width, &output };
        for (int i = 0; i < 5; ++i) knobs[i]->setBounds (276 + i * 141, 284, 124, 142);

        generateBtn.setBounds (20, 442, 168, 40);
        previewBtn.setBounds (196, 442, 116, 40);
        print.setBounds (332, 442, 150, 40);
        exportBtn.setBounds (496, 442, 130, 40);
        dragZone.setBounds (634, 442, 346, 40);
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (statusColour);
        g.setFont (fonts->label (17.0f, 0.03f));
        g.drawText (status, 380, 230, 600, 34, juce::Justification::centredRight);

        drawGroup (g, *fonts, lengthPanel, "LENGTH", theme::violet);
        theme::panel (g, knobPanel.toFloat());
        g.setColour (theme::bone);
        g.setFont (fonts->value (34.0f));
        g.drawText (lengthText, 36, 356, 200, 36, juce::Justification::centredLeft);
        g.setColour (theme::ash);
        g.setFont (fonts->label (15.0f, 0.03f));
        g.drawText (tempoText, 36, 394, 200, 18, juce::Justification::centredLeft);
    }

    void tick (float dt) override
    {
        for (Animated* a : std::initializer_list<Animated*> { &display, &lengthSel, &size, &tone, &lowCut, &width, &output, &print, &dragZone }) a->tick (dt);
        update();
    }
    void settle() { update(); display.settle(); }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.eventComponent != &captureBtn || ! e.mods.isPopupMenu()) return;
        juce::PopupMenu m;
        m.addSectionHeader ("RECORDING LIMIT");
        const int cur = juce::roundToInt (proc.capture.getLimitSeconds());
        for (int s : { 5, 10, 20, 30 }) m.addItem (s, juce::String (s) + " seconds", true, s == cur);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (captureBtn),
                         [safe = SafePointer<ReversePage> (this)] (int r) { if (safe != nullptr && r > 0) safe->proc.setCaptureLimitSeconds ((double) r); });
    }

    juce::String getSummary() const { return summary; }

private:
    using Kind = GhostVerbAudioProcessor::PreviewKind;

    void update()
    {
        using State = AudioCaptureEngine::State;
        proc.ensureSelection();

        const auto state = proc.capture.getState();
        const bool capturing = state == State::Capturing;
        const bool have = state == State::Ready && proc.capture.getNumCaptured() > 0;
        const auto rs = proc.renderer.getStatus();
        const bool rendering = rs == AudioRenderer::Status::Rendering;
        const auto out = proc.renderer.getOutput();
        const bool stale = proc.isResultStale();
        const auto kind = proc.getPreviewKind();
        const double sr = proc.getRate();

        captureBtn.setEnabled (! capturing);
        stopBtn.setEnabled (capturing);
        listenBtn.setEnabled (have);
        listenBtn.setToggleState (kind == Kind::Selection, juce::dontSendNotification);
        listenBtn.setButtonText (kind == Kind::Selection ? "STOP" : "LISTEN");
        generateBtn.setEnabled (have && ! rendering);
        generateBtn.setButtonText (rendering ? "RENDERING" : (out != nullptr && stale ? "UPDATE" : "GENERATE"));
        previewBtn.setEnabled (out != nullptr);
        previewBtn.setToggleState (kind == Kind::Result, juce::dontSendNotification);
        previewBtn.setButtonText (kind == Kind::Result ? "STOP" : "PREVIEW");
        exportBtn.setEnabled (out != nullptr);
        dragZone.setReady (out != nullptr);

        const auto host = proc.getHostInfo();
        const auto len = juce::String ((double) lengthInSamples (lengthSel.getSelected(), host.bpm, host.numerator, host.denominator, sr) / sr, 2) + " s";
        const auto tempo = juce::String (host.bpm, host.bpm == std::floor (host.bpm) ? 0 : 1) + " BPM   " + juce::String (host.numerator) + "/" + juce::String (host.denominator)
                           + (host.tempoFromHost ? "" : "   (no host tempo)");

        auto secs = [] (double s) { return juce::String (s, 1) + " s"; };
        juce::String st;
        auto colour = theme::ash;
        const double captured = (double) proc.capture.getNumCaptured() / juce::jmax (1.0, proc.capture.getSampleRate());
        if (capturing)                                        { st = "REC  " + secs (captured) + " / " + secs (proc.capture.getLimitSeconds()); colour = theme::alarm; summary = "RECORDING"; }
        else if (rendering)                                   { st = "Rendering the swell"; colour = theme::violet.brighter (0.4f); summary = "RENDERING"; }
        else if (rs == AudioRenderer::Status::Failed)         { st = proc.renderer.getError(); colour = theme::alarm; summary = "FAILED"; }
        else if (out != nullptr && stale)                     { st = "Settings changed since the last render"; colour = theme::bone; summary = "CHANGED"; }
        else if (out != nullptr)                              { st = "Swell ready: drag it so its end sits on the attack"; colour = theme::violet.brighter (0.4f); summary = "READY"; }
        else if (have)                                        { st = "Put ATTACK where the word starts, then GENERATE"; summary = "CAPTURED " + secs (captured); }
        else                                                  { st = {}; summary = "EMPTY"; }

        if (st != status || colour != statusColour) { status = st; statusColour = colour; repaint (380, 230, 600, 34); }
        if (len != lengthText || tempo != tempoText) { lengthText = len; tempoText = tempo; repaint (lengthPanel); }
    }

    void exportWav()
    {
        auto out = proc.renderer.getOutput();
        if (out == nullptr) return;
        const auto name = out->file != juce::File() ? out->file.getFileName() : juce::String ("Spoiler.wav");
        chooser = std::make_unique<juce::FileChooser> ("Export WAV (24-bit stereo)",
                                                       juce::File::getSpecialLocation (juce::File::userDesktopDirectory).getChildFile (name), "*.wav");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                              [safe = SafePointer<ReversePage> (this), out] (const juce::FileChooser& fc)
                              {
                                  auto f = fc.getResult();
                                  if (f == juce::File() || safe == nullptr) return;
                                  f = f.withFileExtension ("wav");
                                  juce::String err;
                                  const bool ok = AudioRenderer::writeWav24 (out->audio, out->sampleRate, f, err);
                                  safe->notify (ok ? "Exported " + f.getFileName() : err, ! ok);
                              });
    }

    const juce::Rectangle<int> lengthPanel { 20, 276, 232, 156 }, knobPanel { 260, 276, 720, 156 };

    juce::SharedResourcePointer<theme::Fonts> fonts;
    GhostVerbAudioProcessor& proc;
    Notify notify;
    CaptureDisplay display;
    Segments lengthSel;
    Knob size, tone, lowCut, width, output;
    Lever print;
    DragZone dragZone;
    juce::TextButton captureBtn { "CAPTURE" }, stopBtn { "STOP" }, listenBtn { "LISTEN" }, generateBtn { "GENERATE" }, previewBtn { "PREVIEW" }, exportBtn { "EXPORT WAV" };
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String status, lengthText, tempoText, summary;
    juce::Colour statusColour = theme::ash;
};

//==============================================================================
/** Module 2: chops in front of the vocal, live. */
class PreChopPage : public juce::Component, public Animated
{
public:
    PreChopPage (GhostVerbAudioProcessor& p, Notify n)
        : proc (p), notify (std::move (n)), timeline (p), strip (p), power (p),
          threshold   (p.apvts, ids::pcThreshold, "THRESHOLD",   theme::acid, "How loud a word must be to be detected"),
          sensitivity (p.apvts, ids::pcSens,      "SENSITIVITY", theme::acid, "Low: only new phrases after a pause. High: syllables inside a phrase too"),
          chopLength  (p.apvts, ids::pcLength,    "CHOP LENGTH", theme::acid, "How much of the start of the word is captured and repeated"),
          reps        (p.apvts, ids::pcReps,      "REPETITIONS", theme::acid, "Number of chops before the word"),
          rate        (p.apvts, ids::pcRate,      "RATE",        theme::acid, "Distance between chops, as a note value"),
          rateMs      (p.apvts, ids::pcRateMs,    "RATE",        theme::acid, "Distance between chops, in milliseconds"),
          preRoll     (p.apvts, ids::pcPreRoll,   "PRE-ROLL",    theme::acid, "How early the chops start, in RATE steps. AUTO runs them straight into the word; more steps leave a gap"),
          mix         (p.apvts, ids::pcMix,       "MIX",         theme::acid, "Chop level. 100 % = as loud as the original vocal"),
          sync (p.apvts, ids::pcSync, "SYNC", theme::acid),
          dragZone (theme::acid, "DRAG CHOPS TO YOUR TRACK", "PLAY THE VOCAL TO CAPTURE A WORD")
    {
        for (auto* c : std::initializer_list<juce::Component*> { &timeline, &strip, &power, &threshold, &sensitivity, &chopLength, &reps, &rate, &rateMs, &preRoll, &mix, &sync, &lookahead, &previewBtn, &exportBtn, &dragZone })
            addAndMakeVisible (*c);

        const auto msText = [] (double seconds) { return juce::String (juce::roundToInt (seconds * 1000.0)) + " ms"; };
        rate.note = [this, msText] { return "= " + msText (proc.getPreChopSettings().stepSeconds); };
        rateMs.note = [] { return juce::String ("FREE"); };
        preRoll.note = [this, msText] { const auto s = proc.getPreChopSettings(); return "= " + msText (s.stepSeconds * (s.preRollSteps < 0.25 ? (double) s.repetitions : s.preRollSteps)); };
        chopLength.note = [this, msText]
        {
            const auto s = proc.getPreChopSettings();
            return s.chopSeconds > s.stepSeconds + 0.0005 ? "CUT AT " + msText (s.stepSeconds) : juce::String();
        };

        // a pattern dialled in here always fits; automation never touches the latency
        for (auto* k : { &reps, &rate, &rateMs, &preRoll }) k->onEdited = [this] { proc.fitLookahead(); };
        sync.onEdited = [this] { proc.fitLookahead(); };

        power.setTooltip ("LIVE plays the chops on the track itself. Leave it off if you drag them as a WAV: no latency then");

        previewBtn.onClick = [this]
        {
            if (proc.getPreviewKind() == GhostVerbAudioProcessor::PreviewKind::Chops) proc.stopPreview();
            else if (! proc.previewChops()) notify ("Play the vocal first: no word has been captured yet", true);
        };
        previewBtn.setTooltip ("Hear the chops followed by the word");
        exportBtn.onClick = [this] { exportWav(); };
        dragZone.getFile = [this] (juce::String& err) { return proc.getChopsFileForDrag (err); };
        dragZone.onProblem = [this] (const juce::String& m) { notify (m, true); };
        dragZone.setTooltip ("The word on screen with the current pattern. Place the END of the clip on the attack of the word");
        sync.setTooltip ("On: RATE follows the project tempo. Off: free milliseconds");
        lookahead.setTooltip ("How far ahead the plugin can place chops. This is the latency your DAW compensates");
        lookahead.onClick = [this] { showLookaheadMenu(); };
        updateRate();
    }

    void resized() override
    {
        timeline.setBounds (20, 10, 960, 176);
        strip.setBounds (20, 192, 960, 46);

        power.setBounds (20, 246, 132, 76);
        lookahead.setBounds (20, 350, 132, 30);

        previewBtn.setBounds (20, 446, 132, 38);
        exportBtn.setBounds (160, 446, 130, 38);
        dragZone.setBounds (298, 446, 682, 38);

        threshold.setBounds (170, 272, 108, 142);
        sensitivity.setBounds (282, 272, 108, 142);

        Knob* pattern[] = { &chopLength, &reps, &rate, &preRoll };
        for (int i = 0; i < 4; ++i) pattern[i]->setBounds (414 + i * 109, 272, 106, 142);
        rateMs.setBounds (rate.getBounds());
        sync.setBounds (414 + 2 * 109 + 10, 414, 90, 20);

        mix.setBounds (868, 272, 104, 142);
    }

    void paint (juce::Graphics& g) override
    {
        drawGroup (g, *fonts, { 160, 246, 240, 192 }, "DETECT", theme::acid);
        drawGroup (g, *fonts, { 408, 246, 444, 192 }, "PATTERN", theme::acid);
        drawGroup (g, *fonts, { 860, 246, 120, 192 }, "LEVEL", theme::acid);
        g.setColour (theme::ash);
        g.setFont (fonts->label (15.0f, 0.08f));
        g.drawText ("LOOKAHEAD", 20, 329, 132, 18, juce::Justification::centred);
        g.setFont (fonts->label (14.0f, 0.02f));
        g.drawFittedText (latencyText, 20, 386, 132, 44, juce::Justification::centredTop, 2, 1.0f);
    }

    void tick (float dt) override
    {
        for (Animated* a : std::initializer_list<Animated*> { &timeline, &strip, &power, &threshold, &sensitivity, &chopLength, &reps, &rate, &rateMs, &preRoll, &mix, &sync, &dragZone }) a->tick (dt);
        updateRate();

        const bool ready = proc.hasChops(), playing = proc.getPreviewKind() == GhostVerbAudioProcessor::PreviewKind::Chops;
        previewBtn.setEnabled (ready);
        previewBtn.setToggleState (playing, juce::dontSendNotification);
        previewBtn.setButtonText (playing ? "STOP" : "PREVIEW");
        exportBtn.setEnabled (ready);
        dragZone.setReady (ready);

        lookahead.setButtonText (proc.apvts.getParameter (ids::pcLookahead)->getCurrentValueAsText());
        const int latency = proc.getLatencySamples();
        const auto text = latency > 0 ? juce::String (juce::roundToInt (1000.0 * latency / proc.getRate())) + " ms latency,\ncompensated by the DAW"
                                      : juce::String ("No latency\nwhile LIVE is off");
        if (text != latencyText) { latencyText = text; repaint (20, 386, 132, 44); }
    }
    void settle() { timeline.settle(); }

private:
    void updateRate()
    {
        const bool synced = proc.apvts.getRawParameterValue (ids::pcSync)->load() > 0.5f;
        rate.setVisible (synced);
        rateMs.setVisible (! synced);
    }

    void exportWav()
    {
        auto audio = std::make_shared<juce::AudioBuffer<float>> (proc.renderChops (false));      // what is on screen now, not when the dialog closes
        if (audio->getNumSamples() <= 0) return;
        chooser = std::make_unique<juce::FileChooser> ("Export chops (24-bit stereo)", juce::File::getSpecialLocation (juce::File::userDesktopDirectory).getChildFile ("Spoiler_chops.wav"), "*.wav");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                              [safe = SafePointer<PreChopPage> (this), audio, rate = proc.getRate()] (const juce::FileChooser& fc)
                              {
                                  auto f = fc.getResult();
                                  if (f == juce::File() || safe == nullptr) return;
                                  f = f.withFileExtension ("wav");
                                  juce::String err;
                                  const bool ok = AudioRenderer::writeWav24 (*audio, rate, f, err);
                                  safe->notify (ok ? "Exported " + f.getFileName() : err, ! ok);
                              });
    }

    void showLookaheadMenu()
    {
        auto* p = proc.apvts.getParameter (ids::pcLookahead);
        const int cur = juce::roundToInt (p->convertFrom0to1 (p->getValue()));
        juce::PopupMenu m;
        m.addSectionHeader ("LOOKAHEAD (LATENCY)");
        for (int i = 0; i < kNumLookaheads; ++i)
            m.addItem (i + 1, "Pre-roll up to " + juce::String (kLookaheadSeconds[i], kLookaheadSeconds[i] < 1.0 ? 1 : 0) + " s", true, i == cur);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (lookahead), [safe = SafePointer<PreChopPage> (this), p] (int r)
        {
            if (safe == nullptr || r <= 0) return;
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->convertTo0to1 ((float) (r - 1)));
            p->endChangeGesture();
            safe->proc.updateLatency();
        });
    }

    juce::SharedResourcePointer<theme::Fonts> fonts;
    GhostVerbAudioProcessor& proc;
    Notify notify;
    ChopTimeline timeline;
    DetectorStrip strip;
    PowerButton power;
    Knob threshold, sensitivity, chopLength, reps, rate, rateMs, preRoll, mix;
    Lever sync;
    DragZone dragZone;
    juce::TextButton lookahead, previewBtn { "PREVIEW" }, exportBtn { "EXPORT WAV" };
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String latencyText;
};

//==============================================================================
/** The two module tabs. The marker under them slides together with the pages. */
class ModuleTabs : public juce::Component, public Animated
{
public:
    std::function<void (int)> onSelect;
    float position = 0.0f;                                      // 0 = REVERSE, 1 = PRE-CHOP; set by the editor

    void set (const juce::String& reverseState, bool reverseBusy, bool chopOn, float chopActivity)
    {
        if (reverseState != state || chopOn != on || std::abs (chopActivity - activity) > 0.01f || reverseBusy != busy || position != drawnPosition)
        {
            state = reverseState; busy = reverseBusy; on = chopOn; activity = chopActivity; drawnPosition = position;
            repaint();
        }
    }
    void tick (float) override {}

    void paint (juce::Graphics& g) override
    {
        const float w = (float) getWidth() * 0.5f, h = (float) getHeight();
        g.setColour (theme::seam);
        g.fillRect (0.0f, h - 1.0f, (float) getWidth(), 1.0f);
        for (int i = 0; i < 2; ++i)
        {
            const float sel = 1.0f - std::abs (position - (float) i);
            const auto accent = i == 0 ? theme::violet : theme::acid;
            const juce::Rectangle<float> r ((float) i * w, 0.0f, w, h);
            if (sel > 0.0f) { g.setColour (accent.withAlpha (0.10f * sel)); g.fillRect (r); }
            g.setColour (theme::ash.interpolatedWith (theme::bone, juce::jmax (sel, hover == i ? 0.6f : 0.0f)));
            g.setFont (fonts->display (19.0f, 0.03f));
            g.drawText (i == 0 ? "REVERSE" : "PRE-CHOP", r.withTrimmedLeft (20.0f), juce::Justification::centredLeft);

            const bool lit = i == 0 ? (busy || state == "READY") : on;
            const auto dot = r.withTrimmedRight (20.0f).removeFromRight (8.0f).withSizeKeepingCentre (8.0f, 8.0f);
            g.setColour (lit ? accent.interpolatedWith (theme::bone, i == 1 ? activity : 0.0f) : theme::seam.brighter (0.2f));
            g.fillRect (i == 1 ? dot.expanded (2.5f * activity) : dot);
            g.setColour (lit ? accent.brighter (0.2f) : theme::ash);
            g.setFont (fonts->label (15.0f, 0.06f));
            g.drawText (i == 0 ? state : (on ? "LIVE" : "OFF"), r.withTrimmedRight (38.0f), juce::Justification::centredRight);
        }
        g.setColour (theme::violet.interpolatedWith (theme::acid, position));
        g.fillRect (position * w, h - 3.0f, w, 3.0f);
    }

    void mouseMove (const juce::MouseEvent& e) override { const int i = e.x * 2 / juce::jmax (1, getWidth()); if (i != hover) { hover = i; repaint(); } }
    void mouseExit (const juce::MouseEvent&) override   { hover = -1; repaint(); }
    void mouseDown (const juce::MouseEvent& e) override { if (onSelect) onSelect (juce::jlimit (0, 1, e.x * 2 / juce::jmax (1, getWidth()))); }

private:
    juce::SharedResourcePointer<theme::Fonts> fonts;
    juce::String state;
    bool busy = false, on = false;
    float activity = 0.0f, drawnPosition = -1.0f;
    int hover = -1;
};

//==============================================================================
class GhostVerbAudioProcessorEditor::Content : public juce::Component
{
public:
    explicit Content (GhostVerbAudioProcessor& p)
        : proc (p),
          reverse (p, [this] (const juce::String& m, bool e) { flash (m, e); }),
          chop (p, [this] (const juce::String& m, bool e) { flash (m, e); }),
          compare (p.apvts, ids::bypass, { "PROCESSED", "ORIGINAL" }, theme::bone)
    {
        setLookAndFeel (&laf);
        for (auto* c : std::initializer_list<juce::Component*> { &pages, &tabs, &compare, &prev, &presetBtn, &next, &saveBtn }) addAndMakeVisible (*c);
        pages.addAndMakeVisible (reverse);
        pages.addChildComponent (chop);

        tabs.onSelect = [this] (int i) { select (i); };
        compare.setTooltip ("Compare with the untouched vocal. Both stay in time with the project");
        prev.setTooltip ("Previous preset");
        next.setTooltip ("Next preset");
        saveBtn.setTooltip ("Save the current settings as a preset");
        prev.onClick = [this] { proc.stepPreset (-1); };
        next.onClick = [this] { proc.stepPreset (1); };
        presetBtn.onClick = [this] { showPresetMenu(); };
        saveBtn.onClick = [this] { savePreset(); };

        page = proc.editorPage.load();
        pagePos = (float) page;
        reverse.settle();
        chop.settle();
    }

    ~Content() override { setLookAndFeel (nullptr); }

    void select (int i) { page = i; proc.editorPage.store (i); }
    void jumpTo (int i) { select (i); pagePos = (float) i; layoutPages(); }

    void resized() override
    {
        prev.setBounds (330, 16, 32, 32);
        presetBtn.setBounds (366, 16, 236, 32);
        next.setBounds (606, 16, 32, 32);
        saveBtn.setBounds (642, 16, 64, 32);
        compare.setBounds (752, 16, 228, 32);
        tabs.setBounds (0, 64, getWidth(), 46);
        pages.setBounds (0, 112, getWidth(), 492);
        layoutPages();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (theme::ink);
        g.setColour (theme::bone);
        g.setFont (fonts->display (27.0f, 0.0f));
        g.drawText ("SPOILER", 20, 12, 280, 40, juce::Justification::centredLeft);
        // the mark: a swell that ends in a cut
        juce::Path swell;
        swell.startNewSubPath (158.0f, 42.0f);
        swell.quadraticTo (192.0f, 41.0f, 204.0f, 20.0f);
        swell.lineTo (204.0f, 42.0f);
        swell.closeSubPath();
        g.setColour (theme::violet);                            // the two modules side by side; the open one is at full strength
        g.setOpacity (1.0f - 0.45f * pagePos);
        g.fillPath (swell);
        g.setColour (theme::acid);
        g.setOpacity (0.55f + 0.45f * pagePos);
        for (int i = 0; i < 3; ++i) g.fillRect (208.0f + (float) i * 7.0f, 20.0f, 4.0f, 22.0f);

        // footer
        g.setColour (theme::seam);
        g.fillRect (20, 606, getWidth() - 40, 1);
        g.setFont (fonts->label (15.0f, 0.03f));
        const bool showFlash = flashText.isNotEmpty();
        g.setColour (showFlash ? (flashError ? theme::alarm : theme::bone) : theme::ash);
        g.drawText (showFlash ? flashText : footText, 20, 610, 640, 24, juce::Justification::centredLeft);
        g.setColour (theme::ash.withAlpha (0.8f));
        g.setFont (fonts->label (14.0f, 0.14f));
        g.drawText ("DESIGNED BY EVRIC HUNTER", 600, 610, 356, 24, juce::Justification::centredRight);
    }

    void tick (float dt)
    {
        // page slide
        if (Animated::ease (pagePos, (float) page, dt, 13.0f)) { layoutPages(); repaint (150, 12, 90, 40); }
        if (reverse.isVisible()) reverse.tick (dt); else reverse.settle();
        if (chop.isVisible()) chop.tick (dt);
        compare.tick (dt);

        // tabs: PRE-CHOP blinks on every detected word, also while the other module is open
        const auto triggers = proc.preChop.feed.getTriggersWritten();
        if (triggers != lastTriggers) { lastTriggers = triggers; activity = 1.0f; }
        Animated::ease (activity, 0.0f, dt, 4.0f);
        tabs.position = pagePos;
        const auto state = reverse.getSummary();
        tabs.set (state, state == "RECORDING" || state == "RENDERING", proc.apvts.getRawParameterValue (ids::pcOn)->load() > 0.5f, activity);

        // slower things
        slow += dt;
        if (slow < 0.1f) return;
        slow = 0.0f;
        presetBtn.setButtonText (proc.presets.getName().toUpperCase() + (proc.presets.isModified() ? " *" : ""));
        if (flashText.isNotEmpty() && juce::Time::getMillisecondCounter() > flashUntil) { flashText = {}; repaint (0, 604, getWidth(), 36); }

        const auto host = proc.getHostInfo();
        const bool original = proc.apvts.getRawParameterValue (ids::bypass)->load() > 0.5f;
        const auto text = juce::String (host.bpm, host.bpm == std::floor (host.bpm) ? 0 : 1) + (host.tempoFromHost ? " BPM" : " BPM (no host tempo)")
                          + (original ? "     |     You are hearing the ORIGINAL vocal" : "");
        if (text != footText) { footText = text; repaint (0, 604, getWidth(), 36); }
    }

private:
    void layoutPages()
    {
        const int w = pages.getWidth(), shift = juce::roundToInt (pagePos * (float) w);
        reverse.setBounds (-shift, 0, w, pages.getHeight());
        chop.setBounds (w - shift, 0, w, pages.getHeight());
        reverse.setVisible (pagePos < 0.999f);
        chop.setVisible (pagePos > 0.001f);
    }

    void flash (const juce::String& m, bool isError)
    {
        flashText = m; flashError = isError;
        flashUntil = juce::Time::getMillisecondCounter() + 5000;
        repaint (0, 604, getWidth(), 36);
    }

    void showPresetMenu()
    {
        const auto all = proc.presets.list();
        juce::PopupMenu m;
        juce::String category;
        for (int i = 0; i < (int) all.size(); ++i)
        {
            const auto& e = all[(size_t) i];
            if (e.category != category) { category = e.category; m.addSectionHeader (category); }
            m.addItem (i + 1, e.name, true, e.name == proc.presets.getName());
        }
        m.addSeparator();
        m.addItem (10001, "Save preset...");
        m.addItem (10002, "Open preset folder");
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (presetBtn).withMinimumWidth (236), [safe = SafePointer<Content> (this), all] (int r)
        {
            if (safe == nullptr || r <= 0) return;
            if (r == 10001) safe->savePreset();
            else if (r == 10002) { PresetManager::userFolder().createDirectory(); PresetManager::userFolder().revealToUser(); }
            else if (! safe->proc.loadPreset (all[(size_t) (r - 1)])) safe->flash ("That preset file cannot be read", true);
        });
    }

    void savePreset()
    {
        PresetManager::userFolder().createDirectory();
        chooser = std::make_unique<juce::FileChooser> ("Save preset", PresetManager::userFolder().getChildFile (juce::String ("My preset") + PresetManager::extension),
                                                       juce::String ("*") + PresetManager::extension);
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                              [safe = SafePointer<Content> (this)] (const juce::FileChooser& fc)
                              {
                                  if (safe == nullptr || fc.getResult() == juce::File()) return;
                                  const bool ok = safe->proc.presets.save (fc.getResult());
                                  safe->flash (ok ? "Preset saved" : "The preset could not be saved there", ! ok);
                              });
    }

    GhostLookAndFeel laf;                                       // must outlive the child components
    juce::SharedResourcePointer<theme::Fonts> fonts;
    GhostVerbAudioProcessor& proc;

    juce::Component pages;                                      // clips the sliding modules
    ReversePage reverse;
    PreChopPage chop;
    ModuleTabs tabs;
    Segments compare;
    juce::TextButton prev { "<" }, next { ">" }, presetBtn { "INIT" }, saveBtn { "SAVE" };
    std::unique_ptr<juce::FileChooser> chooser;

    int page = 0;
    float pagePos = 0.0f, activity = 0.0f, slow = 1.0f;
    std::int64_t lastTriggers = 0;
    juce::String footText, flashText;
    bool flashError = false;
    juce::uint32 flashUntil = 0;

    // Runs in step with the display, on the message thread; capped near 60 fps.
    juce::VBlankAttachment vblank { this, [this] (double now)
    {
        const double dt = now - lastFrame;
        if (dt < 1.0 / 75.0) return;
        lastFrame = now;
        tick ((float) juce::jmin (0.1, dt));
    } };
    double lastFrame = 0.0;
};

//==============================================================================
GhostVerbAudioProcessorEditor::GhostVerbAudioProcessorEditor (GhostVerbAudioProcessor& p)
    : juce::AudioProcessorEditor (p), proc (p), content (std::make_unique<Content> (p))
{
    addAndMakeVisible (*content);
    tooltips.setLookAndFeel (&content->getLookAndFeel());

    const float scale = proc.editorScale.load();                // before setSize(): resized() writes it back
    setResizable (true, true);
    setResizeLimits (designWidth * 6 / 10, designHeight * 6 / 10, designWidth * 5 / 2, designHeight * 5 / 2);
    getConstrainer()->setFixedAspectRatio ((double) designWidth / (double) designHeight);
    setSize (juce::roundToInt (scale * designWidth), juce::roundToInt (scale * designHeight));
    advance (0.0f);
}

GhostVerbAudioProcessorEditor::~GhostVerbAudioProcessorEditor() { tooltips.setLookAndFeel (nullptr); }

void GhostVerbAudioProcessorEditor::paint (juce::Graphics& g) { g.fillAll (theme::ink); }

void GhostVerbAudioProcessorEditor::advance (float seconds) { content->tick (seconds); }
void GhostVerbAudioProcessorEditor::showPage (int index)    { content->jumpTo (juce::jlimit (0, 1, index)); }

void GhostVerbAudioProcessorEditor::resized()
{
    const float scale = (float) getWidth() / (float) designWidth;
    proc.editorScale.store (scale);
    content->setBounds (0, 0, designWidth, designHeight);
    content->setTransform (juce::AffineTransform::scale (scale));
}
} // namespace gv
