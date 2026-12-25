#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace gv
{
namespace
{
    juce::File tempRoot() { return juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("GhostVerb"); }
}

GhostVerbAudioProcessor::GhostVerbAudioProcessor()
    : juce::AudioProcessor (BusesProperties()
                                .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                                .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "GHOSTVERB", createParameterLayout()),
      presets (apvts)
{
    auto get = [this] (const char* id) { return apvts.getRawParameterValue (id); };
    raw = { get (ids::pcOn), get (ids::pcSens), get (ids::pcThreshold), get (ids::pcLength), get (ids::pcReps), get (ids::pcSync),
            get (ids::pcRate), get (ids::pcRateMs), get (ids::pcPreRoll), get (ids::pcMix), get (ids::pcLookahead), get (ids::bypass) };

    rendersFolder = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("GHOST VERB");

    // temp folder for this instance; also sweep leftovers (> 1 day) from crashed sessions
    for (const auto& d : tempRoot().findChildFiles (juce::File::findDirectories, false))
        if (d.getLastModificationTime() < juce::Time::getCurrentTime() - juce::RelativeTime::days (1.0))
            d.deleteRecursively();

    sessionDir = tempRoot().getChildFile (juce::String::toHexString (juce::Random::getSystemRandom().nextInt64()));
    startTimerHz (20);          // watches for latency changes; the audio thread never talks to the host about them
}

GhostVerbAudioProcessor::~GhostVerbAudioProcessor()
{
    stopTimer();
    preview.stop();
    renderer.shutdown();    // stop the render thread before deleting the files it may be writing
    sessionDir.deleteRecursively();
}

bool GhostVerbAudioProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    const auto out = l.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
    return out == l.getMainInputChannelSet();
}

void GhostVerbAudioProcessor::prepareToPlay (double sampleRate, int)
{
    currentSampleRate = sampleRate;
    capture.prepare (sampleRate);
    preview.prepare (sampleRate);
    updateLatency();
    preChop.prepare (sampleRate);
}

double GhostVerbAudioProcessor::getTailLengthSeconds() const
{
    return currentSampleRate > 0.0 ? (double) getLatencySamples() / currentSampleRate : 0.0;     // what is still inside the delay
}

void GhostVerbAudioProcessor::readHost() noexcept
{
    // The playhead is only queried here, on the audio thread; the UI reads the atomics.
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            if (auto bpm = pos->getBpm())
                if (*bpm > 1.0 && *bpm < 999.0) { hostBpm.store (*bpm, std::memory_order_relaxed); hostTempoKnown.store (true, std::memory_order_relaxed); }
            if (auto ts = pos->getTimeSignature())
                if (ts->numerator > 0 && ts->denominator > 0)
                {
                    hostNum.store (ts->numerator, std::memory_order_relaxed);
                    hostDen.store (ts->denominator, std::memory_order_relaxed);
                }
        }
}

void GhostVerbAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    readHost();

    for (int ch = getTotalNumInputChannels(); ch < getTotalNumOutputChannels(); ++ch)
        buffer.clear (ch, 0, buffer.getNumSamples());

    capture.process (buffer);       // records the untouched input
    preChop.process (buffer, getPreChopSettings(), raw.on->load (std::memory_order_relaxed) > 0.5f,
                     raw.bypass->load (std::memory_order_relaxed) < 0.5f);     // leaves the buffer alone while there is no lookahead
    preview.mixInto (buffer);       // only adds audio while PREVIEW / LISTEN is playing
}

/** Host bypass: the original signal, still delayed by the latency the host is compensating. */
void GhostVerbAudioProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    readHost();
    for (int ch = getTotalNumInputChannels(); ch < getTotalNumOutputChannels(); ++ch)
        buffer.clear (ch, 0, buffer.getNumSamples());
    preChop.process (buffer, getPreChopSettings(), raw.on->load (std::memory_order_relaxed) > 0.5f, false);
}

//==============================================================================
PreChopSettings GhostVerbAudioProcessor::getPreChopSettings() const noexcept
{
    auto v = [] (const std::atomic<float>* p) { return p->load (std::memory_order_relaxed); };
    PreChopSettings s;
    s.sensitivity = v (raw.sens);
    s.thresholdDb = v (raw.threshold);
    s.chopSeconds = 0.001 * (double) v (raw.length);
    s.repetitions = juce::roundToInt (v (raw.reps));
    s.stepSeconds = v (raw.sync) > 0.5f ? PreChopSettings::stepFromTempo (juce::roundToInt (v (raw.rate)), hostBpm.load (std::memory_order_relaxed))
                                        : 0.001 * (double) v (raw.rateMs);
    s.preRollSteps = (double) v (raw.preRoll);
    s.mix = v (raw.mix);
    return s;
}

double GhostVerbAudioProcessor::getLookaheadSeconds() const noexcept
{
    return kLookaheadSeconds[juce::jlimit (0, kNumLookaheads - 1, juce::roundToInt (raw.lookahead->load()))];
}

void GhostVerbAudioProcessor::updateLatency()
{
    if (raw.on->load() > 0.5f) lookaheadArmed.store (true);
    const double seconds = lookaheadArmed.load() ? getLookaheadSeconds() : 0.0;
    preChop.setLookahead (seconds);
    const int samples = PreChopEngine::latencySamples (seconds, currentSampleRate);
    if (samples != getLatencySamples()) setLatencySamples (samples);
}

void GhostVerbAudioProcessor::setPlainValue (const char* id, float value)
{
    auto* p = apvts.getParameter (id);
    p->beginChangeGesture();
    p->setValueNotifyingHost (p->convertTo0to1 (value));
    p->endChangeGesture();
}

void GhostVerbAudioProcessor::setPreChopFromEditor (bool on)
{
    setPlainValue (ids::pcOn, on ? 1.0f : 0.0f);
    if (on) fitLookahead();
    else    lookaheadArmed.store (false);
    updateLatency();
}

void GhostVerbAudioProcessor::fitLookahead()
{
    const auto s = getPreChopSettings();
    const double needed = s.stepSeconds * (s.preRollSteps < 0.25 ? (double) s.repetitions : s.preRollSteps);
    int index = juce::jlimit (0, kNumLookaheads - 1, juce::roundToInt (raw.lookahead->load()));
    while (index < kNumLookaheads - 1 && kLookaheadSeconds[index] < needed - 1.0e-4) ++index;
    if (index != juce::roundToInt (raw.lookahead->load())) setPlainValue (ids::pcLookahead, (float) index);
}

void GhostVerbAudioProcessor::presetLoaded()
{
    if (raw.on->load() > 0.5f) fitLookahead();
    else                       lookaheadArmed.store (false);
    updateLatency();
}

bool GhostVerbAudioProcessor::loadPreset (const PresetManager::Entry& e)
{
    if (! presets.load (e)) return false;
    presetLoaded();
    return true;
}

void GhostVerbAudioProcessor::stepPreset (int delta)
{
    if (presets.loadRelative (delta)) presetLoaded();
}

GhostVerbAudioProcessor::HostInfo GhostVerbAudioProcessor::getHostInfo() const noexcept
{
    return { hostBpm.load (std::memory_order_relaxed), hostNum.load (std::memory_order_relaxed),
             hostDen.load (std::memory_order_relaxed), hostTempoKnown.load (std::memory_order_relaxed) };
}

//==============================================================================
void GhostVerbAudioProcessor::setSelection (int s, int e) noexcept
{
    selStart.store (s);
    selEnd.store (e);
}

void GhostVerbAudioProcessor::getSelection (int& s, int& e) const noexcept
{
    s = selStart.load();
    e = selEnd.load();
}

void GhostVerbAudioProcessor::ensureSelection()
{
    const int serial = capture.getSerial();
    const int n = capture.getNumCaptured();
    if (capture.getState() == AudioCaptureEngine::State::Capturing || n <= 0 || selSerial.load() == serial) return;

    selSerial.store (serial);
    setSelection ((int) (n * 0.2), (int) (n * 0.6));
}

bool GhostVerbAudioProcessor::startCapture()
{
    stopPreview();
    return capture.start();
}

void GhostVerbAudioProcessor::stopCapture()
{
    capture.stop();
    ensureSelection();
}

void GhostVerbAudioProcessor::setCaptureLimitSeconds (double s) { capture.setLimitSeconds (s); }

juce::File GhostVerbAudioProcessor::makeTempFile (int lengthIndex, double bpm)
{
    static const char* names[] = { "quarter-bar", "half-bar", "1-bar" };
    return sessionDir.getChildFile ("GhostVerb_" + juce::String (names[juce::jlimit (0, 2, lengthIndex)])
                                    + "_" + juce::String (juce::roundToInt (bpm)) + "bpm_"
                                    + juce::String (++tempCounter) + ".wav");
}

juce::String GhostVerbAudioProcessor::generate()
{
    if (capture.getState() == AudioCaptureEngine::State::Capturing) return "Stop the capture first";

    const int n = capture.getNumCaptured();
    if (n <= 0) return "Capture some audio first";

    ensureSelection();
    int s, e;
    getSelection (s, e);
    s = juce::jlimit (0, n, s);
    e = juce::jlimit (0, n, e);
    const double sr = capture.getSampleRate();
    if (e - s < (int) (0.05 * sr)) return "Selection is too short";

    const auto host = getHostInfo();
    const int lengthIndex = (int) apvts.getRawParameterValue (ids::length)->load();

    AudioRenderer::Job job;
    job.selection = capture.copyRange (s, e - s);
    job.sampleRate = sr;
    job.settings.size = apvts.getRawParameterValue (ids::size)->load();
    job.settings.tone = apvts.getRawParameterValue (ids::tone)->load();
    job.settings.width = apvts.getRawParameterValue (ids::width)->load();
    job.settings.outputDb = apvts.getRawParameterValue (ids::output)->load();
    job.lengthSamples = lengthInSamples (lengthIndex, host.bpm, host.numerator, host.denominator, sr);
    job.bpm = host.bpm;
    job.numerator = host.numerator;
    job.denominator = host.denominator;
    job.settings.lowCutHz = apvts.getRawParameterValue (ids::lowCut)->load();
    if (apvts.getRawParameterValue (ids::pcPrint)->load() > 0.5f) job.chops = getPreChopSettings();
    job.attackSample = s;
    job.captureSerial = capture.getSerial();
    job.key = currentKey();
    job.outputFile = makeTempFile (lengthIndex, host.bpm);

    if ((double) job.lengthSamples > ReverseReverbEngine::maxSwellSeconds * sr)
        return "LENGTH is too long at this tempo";

    stopPreview();
    renderer.submit (std::move (job));
    return {};
}

AudioRenderer::Key GhostVerbAudioProcessor::currentKey() const
{
    auto v = [this] (const char* id) { return (double) apvts.getRawParameterValue (id)->load(); };
    int s, e;
    getSelection (s, e);
    const auto host = getHostInfo();
    AudioRenderer::Key k { v (ids::length), v (ids::size), v (ids::tone), v (ids::width), v (ids::output), v (ids::lowCut),
                           (double) s, (double) e, host.bpm, (double) host.numerator / (double) host.denominator, v (ids::pcPrint) };
    if (v (ids::pcPrint) > 0.5)                 // the chop controls only matter when they are printed
    {
        const auto pc = getPreChopSettings();
        k[11] = pc.chopSeconds; k[12] = pc.repetitions; k[13] = pc.stepSeconds; k[14] = pc.preRollSteps; k[15] = (double) pc.mix;
    }
    return k;
}

bool GhostVerbAudioProcessor::isResultStale() const
{
    const auto out = renderer.getOutput();
    return out != nullptr && (out->key != currentKey() || out->captureSerial != capture.getSerial());
}

juce::File GhostVerbAudioProcessor::getFileForDrag (juce::String& error)
{
    auto out = renderer.getOutput();
    if (out == nullptr) { error = "Generate first"; return {}; }
    if (draggedOutput.lock() == out && draggedFile.existsAsFile()) return draggedFile;

    const auto stem = out->file != juce::File() ? out->file.getFileNameWithoutExtension().upToLastOccurrenceOf ("_", false, false) : juce::String ("GhostVerb");
    const auto target = rendersFolder.getNonexistentChildFile (stem + "_" + juce::Time::getCurrentTime().formatted ("%Y%m%d-%H%M%S"), ".wav", false);
    if (! AudioRenderer::writeWav24 (out->audio, out->sampleRate, target, error)) return {};

    draggedOutput = out;
    draggedFile = target;
    return target;
}

juce::AudioBuffer<float> GhostVerbAudioProcessor::renderChops (bool withWord) const
{
    const auto word = preChop.copyWord (selectedWord);
    if (word.getNumSamples() <= 0) return {};

    const auto settings = getPreChopSettings();
    juce::AudioBuffer<float> chops (2, PreChopPattern::make (settings, getRate()).preRoll);
    chops.clear();
    addChopsBeforeEnd (chops, word, settings, getRate());
    if (! withWord) { ReverseReverbEngine::limitPeak (chops); return chops; }

    const int n = word.getNumSamples(), fade = n / 5;
    juce::AudioBuffer<float> all (2, chops.getNumSamples() + n);
    for (int ch = 0; ch < 2; ++ch)
    {
        all.copyFrom (ch, 0, chops, ch, 0, chops.getNumSamples());
        all.copyFrom (ch, chops.getNumSamples(), word, ch, 0, n);
        all.applyGainRamp (ch, all.getNumSamples() - fade, fade, 1.0f, 0.0f);
    }
    ReverseReverbEngine::limitPeak (all);
    return all;
}

juce::File GhostVerbAudioProcessor::getChopsFileForDrag (juce::String& error)
{
    const auto s = getPreChopSettings();
    const std::vector<double> key { (double) selectedWord, s.chopSeconds, (double) s.repetitions, s.stepSeconds, s.preRollSteps, (double) s.mix, getRate() };
    if (key == draggedChopsKey && draggedChopsFile.existsAsFile()) return draggedChopsFile;

    const auto audio = renderChops (false);
    if (audio.getNumSamples() <= 0) { error = "Play the vocal first: no word has been captured yet"; return {}; }

    const auto target = rendersFolder.getNonexistentChildFile ("PreChop_" + juce::String (s.repetitions) + "x_" + juce::String (juce::roundToInt (getHostInfo().bpm)) + "bpm_"
                                                               + juce::Time::getCurrentTime().formatted ("%Y%m%d-%H%M%S"), ".wav", false);
    if (! AudioRenderer::writeWav24 (audio, getRate(), target, error)) return {};
    draggedChopsKey = key;
    draggedChopsFile = target;
    return target;
}

bool GhostVerbAudioProcessor::previewChops()
{
    auto audio = renderChops (true);
    if (audio.getNumSamples() <= 0) return false;
    previewKind.store ((int) PreviewKind::Chops);
    preview.play (std::make_shared<juce::AudioBuffer<float>> (std::move (audio)));
    return true;
}

bool GhostVerbAudioProcessor::previewSelection()
{
    const int n = capture.getNumCaptured();
    if (n <= 0 || capture.getState() == AudioCaptureEngine::State::Capturing) return false;

    int s, e;
    getSelection (s, e);
    s = juce::jlimit (0, n, s);
    e = juce::jlimit (0, n, e);
    if (e <= s) return false;

    previewKind.store ((int) PreviewKind::Selection);
    preview.play (std::make_shared<juce::AudioBuffer<float>> (capture.copyRange (s, e - s)));
    return true;
}

bool GhostVerbAudioProcessor::previewResult()
{
    auto out = renderer.getOutput();
    if (out == nullptr || out->audio.getNumSamples() <= 0) return false;
    if (std::abs (out->sampleRate - currentSampleRate) > 0.5) return false;   // host sample rate changed since render

    previewKind.store ((int) PreviewKind::Result);
    preview.play (std::shared_ptr<const juce::AudioBuffer<float>> (out, &out->audio));
    return true;
}

void GhostVerbAudioProcessor::stopPreview() { preview.stop(); }

GhostVerbAudioProcessor::PreviewKind GhostVerbAudioProcessor::getPreviewKind() const noexcept
{
    return preview.isPlaying() ? (PreviewKind) previewKind.load() : PreviewKind::None;
}

//==============================================================================
juce::AudioProcessorEditor* GhostVerbAudioProcessor::createEditor()
{
    return new GhostVerbAudioProcessorEditor (*this);
}

void GhostVerbAudioProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    auto state = apvts.copyState();
    state.setProperty ("captureLimitSeconds", capture.getLimitSeconds(), nullptr);
    state.setProperty ("lookaheadArmed", lookaheadArmed.load(), nullptr);
    state.setProperty ("editorScale", editorScale.load(), nullptr);
    state.setProperty ("editorPage", editorPage.load(), nullptr);
    state.setProperty ("presetName", presets.getName(), nullptr);
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, dest);
}

void GhostVerbAudioProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
        if (xml->hasTagName (apvts.state.getType()))
        {
            auto tree = juce::ValueTree::fromXml (*xml);
            if (tree.hasProperty ("captureLimitSeconds"))
                capture.setLimitSeconds ((double) tree.getProperty ("captureLimitSeconds"));

            // Parameters that the session does not know (saved by an older version) must go to their default: replaceState()
            // alone would leave them at whatever they are now. Damaged values are treated the same way.
            for (auto* p : getParameters())
                if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (p))
                {
                    auto child = tree.getChildWithProperty ("id", r->paramID);
                    const bool valid = child.isValid() && child.hasProperty ("value") && std::isfinite ((double) child.getProperty ("value"));
                    if (valid) continue;
                    if (! child.isValid())
                    {
                        child = juce::ValueTree ("PARAM");
                        child.setProperty ("id", r->paramID, nullptr);
                        tree.appendChild (child, nullptr);
                    }
                    child.setProperty ("value", r->convertFrom0to1 (r->getDefaultValue()), nullptr);
                }

            apvts.replaceState (tree);

            const float scale = (float) tree.getProperty ("editorScale", 1.0f);
            editorScale.store (std::isfinite (scale) ? juce::jlimit (0.5f, 2.5f, scale) : 1.0f);
            editorPage.store (juce::jlimit (0, 1, (int) tree.getProperty ("editorPage", 0)));
            presets.setNameFromSession (tree.getProperty ("presetName", "Custom").toString());
            lookaheadArmed.store ((bool) tree.getProperty ("lookaheadArmed", false));
            updateLatency();
        }
}
} // namespace gv

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new gv::GhostVerbAudioProcessor();
}
