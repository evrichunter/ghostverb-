// PRE-CHOP: timing, detection, latency, real-time safety and its integration with the processor and the reverse render.
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "TestHelpers.h"

using namespace gv;

namespace
{
    PreChopSettings settings (int reps, double step, double chop, double preRoll = 0.0, float mix = 1.0f)
    {
        PreChopSettings s;
        s.repetitions = reps; s.stepSeconds = step; s.chopSeconds = chop; s.preRollSteps = preRoll; s.mix = mix;
        return s;
    }

    struct Run { juce::AudioBuffer<float> out; std::vector<LiveFeed::Trigger> triggers; int latency = 0; };

    /** Whole signal through a fresh engine. blockSize <= 0: random sizes. */
    Run run (const juce::AudioBuffer<float>& in, double sr, const PreChopSettings& s, double lookahead, int blockSize = 512, bool enabled = true, bool audible = true)
    {
        PreChopEngine e;
        e.setLookahead (lookahead);
        e.prepare (sr);
        Run r;
        r.latency = PreChopEngine::latencySamples (lookahead, sr);
        r.out.makeCopyOf (in);
        juce::Random rnd (3);
        std::int64_t seen = 0;
        for (int pos = 0; pos < in.getNumSamples();)
        {
            const int n = juce::jmin (in.getNumSamples() - pos, blockSize > 0 ? blockSize : 1 + rnd.nextInt (1500));
            float* ch[2] = { r.out.getWritePointer (0, pos), in.getNumChannels() > 1 ? r.out.getWritePointer (1, pos) : nullptr };
            juce::AudioBuffer<float> block (ch, in.getNumChannels(), n);
            e.process (block, s, enabled, audible);
            for (; seen < e.feed.getTriggersWritten(); ++seen) r.triggers.push_back (e.feed.getTrigger (seen));
            pos += n;
        }
        return r;
    }

    float sampleAt (const juce::AudioBuffer<float>& b, int ch, std::int64_t i) { return i >= 0 && i < b.getNumSamples() ? b.getSample (ch, (int) i) : 0.0f; }

    /** Largest difference between two buffers of equal size. */
    float maxDiff (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
    {
        float d = 0.0f;
        for (int c = 0; c < a.getNumChannels(); ++c) for (int i = 0; i < a.getNumSamples(); ++i) d = juce::jmax (d, std::abs (a.getSample (c, i) - b.getSample (c, i)));
        return d;
    }
}

//==============================================================================
struct PreChopEngineTests : public juce::UnitTest
{
    PreChopEngineTests() : juce::UnitTest ("Pre-Chop engine", "PreChop") {}

    /** Compares the output, after removing the reported latency, with "original + chops" computed independently. */
    void checkExact (const juce::AudioBuffer<float>& in, const Run& r, const PreChopSettings& s, double sr, const juce::String& what)
    {
        juce::AudioBuffer<float> expected (in.getNumChannels(), in.getNumSamples());
        for (int c = 0; c < in.getNumChannels(); ++c)
            for (int i = 0; i < in.getNumSamples(); ++i) expected.setSample (c, i, sampleAt (in, c, i - r.latency));

        for (const auto& t : r.triggers)
        {
            const int step = (int) std::llround (s.stepSeconds * sr);
            const int pre = (int) std::llround ((s.preRollSteps > 0.0 ? s.preRollSteps : (double) s.repetitions) * step);
            for (int k = 0; k < s.repetitions; ++k)
            {
                const int before = pre - k * step;
                if (before <= 0 || before > t.maxOffset) continue;
                const int len = juce::jmin (juce::jmin ((int) std::llround (s.chopSeconds * sr), step), before);
                for (int i = 0; i < len; ++i)
                {
                    const std::int64_t at = t.onset - before + i + r.latency;
                    if (at < 0 || at >= in.getNumSamples()) continue;
                    for (int c = 0; c < in.getNumChannels(); ++c)
                        expected.addSample (c, (int) at, sampleAt (in, c, t.onset + i) * s.mix * PreChopPattern::window (i, len, sr));
                }
            }
        }
        const float d = maxDiff (expected, r.out);
        expect (d < 2.0e-6f, what + ": output differs from original + chops by " + juce::String (d, 8));
    }

    void runTest() override
    {
        const double sr = 48000.0;
        const std::vector<testvoice::Word> oneWord { { 1.5, 0.6, 0.6f } };

        beginTest ("P-P-P-P -> WORD: chops land before the word, the word stays exactly where it was");
        for (double rate : { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 })
        {
            const auto in = testvoice::render (rate, 3.5, oneWord, 0.0005f);
            const auto s = settings (4, 0.125, 0.1);
            const auto r = run (in, rate, s, 1.0);
            expectEquals ((int) r.triggers.size(), 1);
            if (r.triggers.size() != 1) continue;
            const double errorMs = 1000.0 * ((double) r.triggers[0].onset / rate - 1.5);
            logMessage ("  " + juce::String (rate, 0) + " Hz: onset found " + juce::String (errorMs, 2) + " ms from the real start, latency " + juce::String (1000.0 * r.latency / rate, 1) + " ms");
            expect (std::abs (errorMs) < 4.0, "onset is off");
            checkExact (in, r, s, rate, "at " + juce::String (rate));

            // and in plain words: sound where there was silence, 4 times, spaced by RATE, before the word
            for (int k = 0; k < 4; ++k)
            {
                const auto at = (int) ((1.5 - 0.5 + 0.125 * k) * rate) + r.latency;
                expect (r.out.getMagnitude (0, at, (int) (0.09 * rate)) > 0.1f, "chop " + juce::String (k + 1) + " missing");
                expect (r.out.getMagnitude (0, at + (int) (0.106 * rate), (int) (0.012 * rate)) < 0.01f, "no gap after chop " + juce::String (k + 1));
            }
        }

        beginTest ("Every pattern is placed exactly: subdivisions, gap before the word, short pre-roll, overlap limit, mono");
        {
            const auto in = testvoice::render (sr, 5.0, { { 2.5, 0.5, 0.5f }, { 4.0, 0.4, 0.7f } }, 0.0003f);
            const auto mono = testvoice::render (sr, 5.0, { { 2.5, 0.5, 0.5f } }, 0.0003f, 1);
            for (const auto& s : { settings (1, 0.5, 0.2), settings (16, 0.03125, 0.026), settings (6, 1.0 / 12.0, 0.07), settings (4, 0.125, 0.1, 6.0),
                                   settings (8, 0.1, 0.08, 3.0), settings (4, 0.1, 0.4), settings (4, 0.111, 0.09, 2.5, 0.4f), settings (8, 0.25, 0.2, 0.0, 1.5f) })
            {
                const auto r = run (in, sr, s, 2.0);
                expectEquals ((int) r.triggers.size(), 2);
                checkExact (in, r, s, sr, juce::String (s.repetitions) + " x " + juce::String (s.stepSeconds, 3));
                const auto m = run (mono, sr, s, 2.0);
                expectEquals ((int) m.triggers.size(), 1);
                checkExact (mono, m, s, sr, "mono");
            }
            // too long for the lookahead: the chops that do not fit are left out, the others stay in place
            const auto s = settings (8, 0.125, 0.1);
            const auto r = run (in, sr, s, 0.5);
            expectEquals (r.triggers.front().pattern.numPlaying (r.triggers.front().maxOffset), 4);
            checkExact (in, r, s, sr, "lookahead too short");
        }

        beginTest ("Same result for every host buffer size");
        {
            const auto in = testvoice::render (sr, 4.0, { { 1.2, 0.4, 0.6f }, { 2.6, 0.5, 0.4f } }, 0.0005f);
            const auto s = settings (5, 0.1, 0.08);
            const auto ref = run (in, sr, s, 1.0, 512);
            for (int size : { 1, 17, 64, 480, 1024, 4096, 0 })
                expect (juce::exactlyEqual (maxDiff (ref.out, run (in, sr, s, 1.0, size).out), 0.0f), "differs with blocks of " + juce::String (size));
        }

        beginTest ("Detection: soft and hard starts, clicks, noise, threshold, sensitivity");
        {
            const auto s = settings (4, 0.1, 0.08);
            struct Start { const char* name; double consonant, attack, tolerance; };
            for (const auto& w : { Start { "plosive", 0.015, 0.003, 4.0 }, Start { "vowel", 0.0, 0.010, 6.0 }, Start { "soft vowel", 0.0, 0.040, 14.0 }, Start { "fricative", 0.09, 0.010, 6.0 } })
                for (float level : { 0.2f, 0.9f })
                {
                    const auto r = run (testvoice::render (sr, 3.0, { { 1.5, 0.6, level, w.consonant, w.attack } }, 0.0005f), sr, s, 1.0);
                    expectEquals ((int) r.triggers.size(), 1, w.name);
                    if (! r.triggers.empty())
                    {
                        const double e = 1000.0 * ((double) r.triggers[0].onset / sr - 1.5);
                        logMessage ("  " + juce::String (w.name) + " @ " + juce::String (level, 1) + ": " + juce::String (e, 1) + " ms");
                        expect (std::abs (e) <= w.tolerance, juce::String (w.name) + " onset off by " + juce::String (e, 1) + " ms");
                    }
                }

            auto clicks = testvoice::render (sr, 3.0, {}, 0.0005f);
            for (int i = 0; i < 20; ++i) { clicks.setSample (0, 30000 + i, 0.9f); clicks.setSample (0, 90000, -0.9f); }
            expectEquals ((int) run (clicks, sr, s, 1.0).triggers.size(), 0, "clicks must not trigger");
            expectEquals ((int) run (testvoice::render (sr, 3.0, {}, 0.01f), sr, s, 1.0).triggers.size(), 0, "background noise must not trigger");

            auto high = s;
            high.thresholdDb = -3.0f;
            expectEquals ((int) run (testvoice::render (sr, 3.0, { { 1.5, 0.6, 0.2f } }), sr, high, 1.0).triggers.size(), 0, "below THRESHOLD");

            // phrase of four syllables without real pauses, then a new phrase
            const auto phrase = testvoice::render (sr, 5.0, { { 1.5, 0.22, 0.5f }, { 1.75, 0.22, 0.6f }, { 2.0, 0.22, 0.5f }, { 2.25, 0.4, 0.6f }, { 3.8, 0.4, 0.6f } }, 0.0005f);
            auto low = settings (1, 0.1, 0.08), all = low;
            low.sensitivity = 0.0f; all.sensitivity = 1.0f;
            const auto phrases = run (phrase, sr, low, 1.0).triggers.size(), syllables = run (phrase, sr, all, 1.0).triggers.size();
            logMessage ("  triggers: sensitivity 0 % = " + juce::String ((int) phrases) + ", 100 % = " + juce::String ((int) syllables));
            expectEquals ((int) phrases, 2);
            expectEquals ((int) syllables, 5);
        }

        beginTest ("No lookahead = buffer untouched; module off or comparing = pure delay (nulls against the original)");
        {
            const auto in = testvoice::render (sr, 3.0, oneWord, 0.001f);
            const auto s = settings (4, 0.125, 0.1);
            expect (juce::exactlyEqual (maxDiff (in, run (in, sr, s, 0.0).out), 0.0f), "touched the audio with no lookahead");
            for (bool enabled : { false, true })
            {
                const auto r = run (in, sr, s, 1.0, 512, enabled, false);
                bool exact = true;
                for (int i = 0; i < in.getNumSamples(); ++i) exact &= juce::exactlyEqual (r.out.getSample (0, i), sampleAt (in, 0, i - r.latency));
                expect (exact, "original is not bit-exact");
            }
        }

        beginTest ("No clicks when the module, the mix or the lookahead change while audio runs");
        {
            PreChopEngine e;
            e.setLookahead (1.0);
            e.prepare (sr);
            const auto word = testvoice::render (sr, 12.0, { { 1.5, 0.5, 0.5f }, { 3.0, 0.5, 0.5f }, { 4.5, 0.5, 0.5f }, { 6.0, 0.5, 0.5f }, { 7.5, 0.5, 0.5f }, { 9.0, 0.5, 0.5f } });
            float natural = 0.0f, worst = 0.0f, last = 0.0f;
            for (int i = 1; i < word.getNumSamples(); ++i) natural = juce::jmax (natural, std::abs (word.getSample (0, i) - word.getSample (0, i - 1)));
            juce::Random r (9);
            for (int pos = 0; pos + 256 <= word.getNumSamples(); pos += 256)
            {
                juce::AudioBuffer<float> b (2, 256);
                for (int c = 0; c < 2; ++c) b.copyFrom (c, 0, word, c, pos, 256);
                auto s = settings (1 + r.nextInt (12), 0.05 + 0.2 * r.nextDouble(), 0.02 + 0.2 * r.nextDouble(), 0.0, 1.5f * r.nextFloat());
                if (r.nextInt (120) == 0) e.setLookahead (r.nextBool() ? 0.5 : 2.0);
                e.process (b, s, (pos / 256 / 60) % 2 == 0, r.nextInt (10) > 0);
                for (int i = 0; i < 256; ++i) { worst = juce::jmax (worst, std::abs (b.getSample (0, i) - last)); last = b.getSample (0, i); }
            }
            logMessage ("  largest step in the material " + juce::String (natural, 3) + ", in the output " + juce::String (worst, 3));
            expect (worst < natural * 2.6f, "discontinuity");               // original + a chop at up to 150 %
        }

        beginTest ("Invalid audio and invalid settings never get through");
        {
            auto in = testvoice::render (sr, 3.0, oneWord);
            in.setSample (0, 5000, std::nanf ("")); in.setSample (1, 5001, INFINITY); in.setSample (0, 73000, -INFINITY);
            auto bad = settings (-5, std::nan (""), INFINITY, -3.0, std::nanf (""));
            bad.sensitivity = std::nanf (""); bad.thresholdDb = std::nanf ("");
            for (const auto& s : { settings (4, 0.125, 0.1), bad, settings (9999, 0.0, 0.0), settings (16, 1.0e9, 1.0e9, 1.0e9) })
            {
                const auto r = run (in, sr, s, 4.0, 333);
                bool ok = true;
                for (int c = 0; c < 2; ++c) for (int i = 0; i < r.out.getNumSamples(); ++i) ok &= std::isfinite (r.out.getSample (c, i)) && std::abs (r.out.getSample (c, i)) < 8.0f;
                expect (ok, "bad samples in the output");
            }
        }

        beginTest ("Real time: no allocation, small and steady cost");
        for (double rate : { 48000.0, 192000.0 })
        {
            PreChopEngine e;
            e.setLookahead (4.0);
            e.prepare (rate);
            std::vector<testvoice::Word> words;
            for (int i = 0; i < 20; ++i) words.push_back ({ 0.5 * i, 0.3, 0.6f });
            const auto in = testvoice::render (rate, 10.0, words);
            const auto s = settings (16, 0.03, 0.03);
            juce::AudioBuffer<float> b (2, 256);
            double total = 0.0;
            startAllocationTracking();
            for (int pos = 0; pos + 256 <= in.getNumSamples(); pos += 256)
            {
                for (int c = 0; c < 2; ++c) b.copyFrom (c, 0, in, c, pos, 256);
                const auto t0 = juce::Time::getMillisecondCounterHiRes();
                e.process (b, s, true, true);
                total += juce::Time::getMillisecondCounterHiRes() - t0;
            }
            expectEquals (stopAllocationTracking(), 0);
            const double load = total / 10000.0 * 100.0;
            logMessage ("  " + juce::String (rate, 0) + " Hz, 16 chops back to back: " + juce::String (load, 2) + " % of one core");
            expect (load < 25.0, "too slow");
            expect (e.feed.getTriggersWritten() > 10, "nothing was triggered");
        }
    }
};

//==============================================================================
struct PreChopProcessorTests : public juce::UnitTest
{
    PreChopProcessorTests() : juce::UnitTest ("Pre-Chop in the plugin", "PreChopPlugin") {}

    static constexpr int blk = 512;

    static void set (GhostVerbAudioProcessor& p, const char* id, float value) { auto* q = p.apvts.getParameter (id); q->setValueNotifyingHost (q->convertTo0to1 (value)); }
    static float get (GhostVerbAudioProcessor& p, const char* id) { return p.apvts.getRawParameterValue (id)->load(); }

    static juce::AudioBuffer<float> play (GhostVerbAudioProcessor& p, const juce::AudioBuffer<float>& in, bool hostBypass = false)
    {
        juce::MidiBuffer midi;
        juce::AudioBuffer<float> out (in);
        for (int pos = 0; pos + blk <= in.getNumSamples(); pos += blk)
        {
            float* ch[2] = { out.getWritePointer (0, pos), out.getWritePointer (1, pos) };
            juce::AudioBuffer<float> b (ch, 2, blk);
            if (hostBypass) p.processBlockBypassed (b, midi); else p.processBlock (b, midi);
        }
        return out;
    }

    void runTest() override
    {
        const double sr = 48000.0;
        const auto vocal = testvoice::render (sr, 3.0, { { 1.5, 0.6, 0.6f } }, 0.0005f);
        const auto nulls = [&] (const juce::AudioBuffer<float>& out, int latency)
        {
            for (int i = 0; i < out.getNumSamples() - blk; ++i) if (! juce::exactlyEqual (out.getSample (0, i), sampleAt (vocal, 0, i - latency))) return false;
            return true;
        };

        beginTest ("Latency: zero until the module is used, then exactly what the audio is delayed by");
        {
            GhostVerbAudioProcessor p;
            p.setPlayConfigDetails (2, 2, sr, blk);
            p.prepareToPlay (sr, blk);
            expectEquals (p.getLatencySamples(), 0);
            expect (nulls (play (p, vocal), 0), "module never used: the plugin must be transparent, as version 1");

            p.setPreChopFromEditor (true);
            const int latency = p.getLatencySamples();
            expectEquals (latency, (int) std::ceil (1.0 * sr) + (int) std::ceil (0.07 * sr));
            expectWithinAbsoluteError (p.getTailLengthSeconds(), latency / sr, 1.0e-6);
            p.prepareToPlay (sr, blk);
            const auto out = play (p, vocal);
            expect (! nulls (out, latency), "no chops");
            expect (out.getMagnitude (0, (int) (1.02 * sr) + latency, 3000) > 0.1f, "first chop (4 x 1/16 at 120 BPM = 0.5 s early) missing");

            p.prepareToPlay (sr, blk);
            expect (nulls (play (p, vocal, true), latency), "host bypass must be the original, aligned");
            set (p, ids::bypass, 1.0f);
            p.prepareToPlay (sr, blk);
            expect (nulls (play (p, vocal), latency), "ORIGINAL must be the original, aligned");
            set (p, ids::bypass, 0.0f);

            // automation of the switch must not move the plugin in time; the editor switch gives the latency back
            set (p, ids::pcOn, 0.0f); p.updateLatency();
            expectEquals (p.getLatencySamples(), latency);
            p.setPreChopFromEditor (true); p.setPreChopFromEditor (false);
            expectEquals (p.getLatencySamples(), 0);

            // pattern longer than the lookahead: the editor raises it
            set (p, ids::pcRate, 3.0f); set (p, ids::pcReps, 8.0f);          // 8 x 1/8 at 120 BPM = 2 s
            p.setPreChopFromEditor (true);
            expectEquals (p.getLookaheadSeconds(), 2.0);
            p.prepareToPlay (96000.0, blk);
            expectEquals (p.getLatencySamples(), (int) std::ceil (2.0 * 96000.0) + (int) std::ceil (0.07 * 96000.0));
        }

        beginTest ("RATE follows the project tempo; free mode does not");
        {
            for (int i = 0; i < kNumRates; ++i) expectWithinAbsoluteError (PreChopSettings::stepFromTempo (i, 90.0), kRates[i].beats * 60.0 / 90.0, 1.0e-12);
            GhostVerbAudioProcessor p;
            struct Head : juce::AudioPlayHead { double bpm = 90.0; juce::Optional<PositionInfo> getPosition() const override { PositionInfo i; i.setBpm (bpm); return i; } } head;
            p.setPlayHead (&head);
            p.prepareToPlay (sr, blk);
            juce::AudioBuffer<float> b (2, blk); b.clear(); juce::MidiBuffer midi;
            p.processBlock (b, midi);
            expectWithinAbsoluteError (p.getPreChopSettings().stepSeconds, 0.25 * 60.0 / 90.0, 1.0e-9);
            head.bpm = 140.0; p.processBlock (b, midi);
            expectWithinAbsoluteError (p.getPreChopSettings().stepSeconds, 0.25 * 60.0 / 140.0, 1.0e-9);
            set (p, ids::pcSync, 0.0f); set (p, ids::pcRateMs, 80.0f);
            expectWithinAbsoluteError (p.getPreChopSettings().stepSeconds, 0.080, 1.0e-3);
            p.setPlayHead (nullptr);
        }

        beginTest ("Sessions saved with version 1 open unchanged, new parameters at their defaults");
        {
            const juce::String v1 = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><GHOSTVERB captureLimitSeconds=\"10.0\"><PARAM id=\"length\" value=\"2.0\"/>"
                                    "<PARAM id=\"output\" value=\"-9.6\"/><PARAM id=\"size\" value=\"0.8\"/><PARAM id=\"tone\" value=\"0.25\"/><PARAM id=\"width\" value=\"1.5\"/></GHOSTVERB>";
            juce::MemoryBlock mb;
            juce::AudioProcessor::copyXmlToBinary (*juce::parseXML (v1), mb);
            GhostVerbAudioProcessor p;
            p.prepareToPlay (sr, blk);
            p.setPreChopFromEditor (true); set (p, ids::lowCut, 400.0f);        // something else was loaded before
            p.setStateInformation (mb.getData(), (int) mb.getSize());
            expectEquals (get (p, ids::length), 2.0f);
            expectWithinAbsoluteError (get (p, ids::size), 0.8f, 1.0e-4f);
            expectWithinAbsoluteError (get (p, ids::tone), 0.25f, 1.0e-4f);
            expectWithinAbsoluteError (get (p, ids::width), 1.5f, 1.0e-4f);
            expectWithinAbsoluteError (get (p, ids::output), -9.6f, 1.0e-4f);
            expectEquals (p.capture.getLimitSeconds(), 10.0);
            expectEquals (get (p, ids::pcOn), 0.0f);
            expectEquals (get (p, ids::lowCut), kLowCutOffHz);
            expectEquals (p.getLatencySamples(), 0);

            // damaged state
            const auto broken = v1.replace ("0.8", "nan").replace ("-9.6", "1e30");
            juce::MemoryBlock mb2;
            juce::AudioProcessor::copyXmlToBinary (*juce::parseXML (broken), mb2);
            p.setStateInformation (mb2.getData(), (int) mb2.getSize());
            expect (std::isfinite (get (p, ids::size)) && get (p, ids::output) <= 12.0f, "damaged values accepted");
            p.setStateInformation ("garbage", 7);
        }

        beginTest ("Version 2 session round trip, latency included");
        {
            GhostVerbAudioProcessor p, q;
            p.prepareToPlay (sr, blk); q.prepareToPlay (sr, blk);
            set (p, ids::pcReps, 7.0f); set (p, ids::pcPreRoll, 9.5f); set (p, ids::pcRate, 5.0f); p.editorPage = 1; p.editorScale = 1.4f;
            p.setPreChopFromEditor (true);
            set (p, ids::pcOn, 0.0f);                                           // switched off by automation: stays armed
            juce::MemoryBlock mb; p.getStateInformation (mb);
            q.setStateInformation (mb.getData(), (int) mb.getSize());
            for (auto* a : p.getParameters()) expectWithinAbsoluteError (q.getParameters()[a->getParameterIndex()]->getValue(), a->getValue(), 1.0e-4f);
            expectEquals (q.getLatencySamples(), p.getLatencySamples());
            expect (q.getLatencySamples() > 0 && q.editorPage == 1 && std::abs (q.editorScale - 1.4f) < 1.0e-4f, "editor state");
        }

        beginTest ("Presets: all load while audio runs, user presets round trip, typed values are understood");
        {
            GhostVerbAudioProcessor p;
            p.prepareToPlay (sr, blk);
            juce::MidiBuffer midi;
            bool finite = true;
            const auto presets = p.presets.list();
            expect (presets.size() >= 15, "factory presets missing");
            for (const auto& e : presets)
            {
                if (e.file != juce::File()) continue;
                expect (p.loadPreset (e), e.name);
                expect (p.presets.getName() == e.name && ! p.presets.isModified(), "name / modified flag: " + e.name);
                if (get (p, ids::pcOn) > 0.5f)
                {
                    const auto pat = p.getPreChopPattern();
                    expectEquals (pat.numPlaying ((int) std::ceil (p.getLookaheadSeconds() * sr)), pat.count, e.name + " does not fit its lookahead");
                }
                for (int i = 0; i < 40; ++i)
                {
                    juce::AudioBuffer<float> b (2, blk);
                    for (int c = 0; c < 2; ++c) b.copyFrom (c, 0, vocal, c, 70000 + i * blk, blk);
                    p.processBlock (b, midi);
                    finite &= std::isfinite (b.getMagnitude (0, blk)) && b.getMagnitude (0, blk) < 6.0f;
                }
            }
            expect (finite, "bad audio while switching presets");

            const auto f = juce::File::createTempFile (PresetManager::extension);
            set (p, ids::pcReps, 11.0f); set (p, ids::size, 0.33f);
            expect (p.presets.isModified(), "modified flag");
            expect (p.presets.save (f), "save");
            p.loadPreset (presets.front());
            expectEquals (get (p, ids::pcReps), 4.0f);
            expect (p.loadPreset ({ "x", "USER", f }), "load");
            expectEquals (get (p, ids::pcReps), 11.0f);
            expectWithinAbsoluteError (get (p, ids::size), 0.33f, 1.0e-3f);
            f.replaceWithText ("not a preset");
            expect (! p.loadPreset ({ "x", "USER", f }), "a damaged preset must be refused");
            f.deleteFile();

            const auto typed = [&] (const char* id, const char* text) { auto* q = p.apvts.getParameter (id); return q->convertFrom0to1 (q->getValueForText (text)); };
            expectWithinAbsoluteError (typed (ids::size, "65 %"), 0.65f, 1.0e-3f);
            expectWithinAbsoluteError (typed (ids::output, "-6.5 dB"), -6.5f, 1.0e-2f);
            expectWithinAbsoluteError (typed (ids::pcLength, "120"), 120.0f, 0.6f);
            expectWithinAbsoluteError (typed (ids::pcPreRoll, "auto"), 0.0f, 1.0e-3f);
            expectWithinAbsoluteError (typed (ids::lowCut, "off"), kLowCutOffHz, 1.0e-3f);
            expectWithinAbsoluteError (typed (ids::pcRate, "1/8T"), 5.0f, 1.0e-3f);
        }

        beginTest ("CHOPS IN WAV: the reverse render gets the chops, ending on the attack; off = same file as before");
        {
            const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("ghostverb_drag_test");
            dir.deleteRecursively();
            juce::File dragged;
            {
                GhostVerbAudioProcessor p;
                p.rendersFolder = dir;
                p.prepareToPlay (sr, blk);
                p.startCapture(); play (p, vocal); p.stopCapture();
                const int attack = (int) (1.5 * sr);
                p.setSelection (attack, (int) (2.05 * sr));

                const auto render = [&]
                {
                    expect (p.generate().isEmpty(), "generate");
                    for (int i = 0; i < 3000 && p.renderer.getStatus() == AudioRenderer::Status::Rendering; ++i) juce::Thread::sleep (5);
                    expect (p.renderer.getStatus() == AudioRenderer::Status::Ready, "render");
                    return p.renderer.getOutput();
                };
                const auto plain = render();
                expect (! p.isResultStale(), "fresh result reported as stale");
                set (p, ids::pcReps, 3.0f);
                expect (! p.isResultStale(), "chop controls do not matter while they are not printed");
                set (p, ids::pcPrint, 1.0f);
                expect (p.isResultStale(), "stale flag");
                const auto both = render();
                expectEquals (both->audio.getNumSamples(), plain->audio.getNumSamples());

                const int total = both->audio.getNumSamples(), step = 6000, len = 4800;           // 1/16 at 120 BPM, 100 ms
                float worst = 0.0f;
                for (int i = 0; i < total; ++i)
                {
                    float e = plain->audio.getSample (0, i);
                    for (int k = 1; k <= 3; ++k) { const int c = i - (total - k * step); if (c >= 0 && c < len) e += vocal.getSample (0, attack + c) * PreChopPattern::window (c, len, sr); }
                    worst = juce::jmax (worst, std::abs (e - both->audio.getSample (0, i)));
                }
                expect (worst < 1.0e-4f || both->audio.getMagnitude (0, total) > 0.979f, "printed chops are misplaced: " + juce::String (worst));

                juce::String err;
                dragged = p.getFileForDrag (err);
                expect (dragged.existsAsFile() && dragged.getParentDirectory() == dir, "drag file: " + err);
                expect (p.getFileForDrag (err) == dragged, "dragging twice must not create a second copy");
            }
            expect (dragged.existsAsFile(), "the dragged WAV must outlive the plugin: the playlist still points at it");
            dir.deleteRecursively();
        }

        beginTest ("Chops as WAV: works with the live module off, exact placement, survives the plugin, any pre-roll");
        {
            const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("ghostverb_chops_test");
            dir.deleteRecursively();
            juce::File file;
            {
                GhostVerbAudioProcessor p;
                p.rendersFolder = dir;
                p.prepareToPlay (sr, blk);
                juce::String err;
                expect (! p.getChopsFileForDrag (err).existsAsFile() && err.isNotEmpty() && ! p.previewChops(), "no word yet: must say so");

                juce::AudioBuffer<float> b (2, blk);
                juce::MidiBuffer midi;
                int allocs = 0;
                for (int pos = 0; pos + blk <= vocal.getNumSamples(); pos += blk)
                {
                    for (int c = 0; c < 2; ++c) b.copyFrom (c, 0, vocal, c, pos, blk);
                    startAllocationTracking(); p.processBlock (b, midi); allocs += stopAllocationTracking();
                }
                expectEquals (allocs, 0);
                expectEquals (p.getLatencySamples(), 0);
                expectEquals ((int) p.preChop.feed.getTriggersWritten(), 1);
                const auto onset = p.preChop.feed.getTrigger (0).onset;
                p.selectWord (onset);
                expect (p.hasChops(), "word not stored");

                set (p, ids::pcRate, 0.0f); set (p, ids::pcReps, 12.0f);               // 12 x 1/4 at 120 BPM = 6 s: more than any lookahead
                const auto audio = p.renderChops (false);
                expectEquals (audio.getNumSamples(), (int) (6.0 * sr));
                float worst = 0.0f;
                for (int k = 0; k < 12; ++k) for (int i = 0; i < 4800; ++i)
                    for (int c = 0; c < 2; ++c) worst = juce::jmax (worst, std::abs (audio.getSample (c, k * 24000 + i) - vocal.getSample (c, (int) onset + i) * PreChopPattern::window (i, 4800, sr)));
                expect (worst < 1.0e-6f, "chops differ from the word");

                file = p.getChopsFileForDrag (err);
                expect (file.existsAsFile() && file.getParentDirectory() == dir, err);
                expect (p.getChopsFileForDrag (err) == file, "same chops: same file");
                set (p, ids::pcReps, 3.0f);
                expect (p.getChopsFileForDrag (err) != file, "new pattern: new file");

                expect (p.previewChops() && p.getPreviewKind() == GhostVerbAudioProcessor::PreviewKind::Chops, "preview");
                b.clear(); p.processBlock (b, midi);
                expect (b.getMagnitude (0, blk) > 0.01f, "preview is silent");
            }
            expect (file.existsAsFile(), "the dragged WAV must outlive the plugin");
            dir.deleteRecursively();
        }

        beginTest ("LOW CUT: removes lows from the swell, OFF leaves the render untouched");
        {
            const auto sel = testvoice::render (sr, 0.5, { { 0.0, 0.5, 0.6f, 0.01, 0.005, 60.0 } });
            const auto swell = [&] (float hz)
            {
                ReverseReverbEngine::Settings s; s.lowCutHz = hz;
                ReverseReverbEngine::FullRender full;
                ReverseReverbEngine::renderFull (sel, sr, s, 48000, full);
                return ReverseReverbEngine::extractSwell (full, 48000, sr, 0.0f);
            };
            const auto lows = [&] (juce::AudioBuffer<float> b) { juce::IIRFilter f; f.setCoefficients (juce::IIRCoefficients::makeLowPass (sr, 90.0)); f.processSamples (b.getWritePointer (0), b.getNumSamples()); return b.getRMSLevel (0, 0, b.getNumSamples()); };
            const auto off = swell (0.0f), atMin = swell (kLowCutOffHz), cut = swell (300.0f);
            expect (juce::exactlyEqual (maxDiff (off, atMin), 0.0f), "OFF must be identical to version 1");
            const float db = juce::Decibels::gainToDecibels (lows (cut) / lows (off));
            logMessage ("  energy below 90 Hz with LOW CUT at 300 Hz: " + juce::String (db, 1) + " dB");
            expect (db < -12.0f, "low cut does nothing");
        }
    }
};

//==============================================================================
struct PreChopEditorTests : public juce::UnitTest
{
    PreChopEditorTests() : juce::UnitTest ("Pre-Chop page", "Editor") {}

    void save (juce::AudioProcessorEditor& ed, const juce::String& name)
    {
        const auto dir = juce::SystemStats::getEnvironmentVariable ("GHOSTVERB_SNAPSHOT_DIR", {});
        const auto img = ed.createComponentSnapshot (ed.getLocalBounds(), true, 1.5f);
        expect (img.isValid());
        if (dir.isEmpty()) return;
        auto f = juce::File (dir).getChildFile (name);
        f.deleteFile();
        juce::FileOutputStream out (f);
        juce::PNGImageFormat().writeImageToStream (img, out);
    }

    void runTest() override
    {
        beginTest ("Every state of the timeline draws: off, armed, chopping, vocal, chops that do not fit; page transition");
        const double sr = 48000.0;
        GhostVerbAudioProcessor p;
        p.prepareToPlay (sr, 512);
        GhostVerbAudioProcessorEditor ed (p);
        ed.showPage (1);
        ed.advance (0.5f);
        save (ed, "chop_off.png");

        p.setPreChopFromEditor (true);
        const auto vocal = testvoice::render (sr, 6.0, { { 0.6, 0.35, 0.35f }, { 1.4, 0.3, 0.3f, 0.02, 0.01, 210.0 }, { 3.0, 0.7, 0.6f, 0.03, 0.006 }, { 4.6, 0.5, 0.5f } }, 0.001f);
        juce::MidiBuffer midi;
        const int latency = p.getLatencySamples();
        double paint = 0.0;
        int frames = 0;
        juce::Image canvas (juce::Image::ARGB, ed.getWidth(), ed.getHeight(), true);
        for (int pos = 0; pos + 512 <= vocal.getNumSamples(); pos += 512)
        {
            juce::AudioBuffer<float> b (2, 512);
            for (int c = 0; c < 2; ++c) b.copyFrom (c, 0, vocal, c, pos, 512);
            p.processBlock (b, midi);
            ed.advance (0.0107f);
            const double t = (double) (pos + 512 - latency) / sr;                   // what is being heard
            const auto passed = [&] (double s) { return t >= s && t - 512.0 / sr < s; };
            if (passed (2.5 + 0.29)) save (ed, "chop_running.png");
            if (passed (3.04)) save (ed, "chop_vocal.png");
            if (pos % 8192 == 0) { const auto a = juce::Time::getMillisecondCounterHiRes(); juce::Graphics g (canvas); ed.paintEntireComponent (g, true); paint += juce::Time::getMillisecondCounterHiRes() - a; ++frames; }
        }
        logMessage ("  full window repaint: " + juce::String (paint / juce::jmax (1, frames), 2) + " ms (software renderer)");
        expect (paint / frames < 400.0, "painting is far too slow");       // generous: CI machines and sanitizer builds

        auto* reps = p.apvts.getParameter (ids::pcReps);
        reps->setValueNotifyingHost (reps->convertTo0to1 (12.0f));                  // as automation would: the lookahead is not raised
        ed.advance (1.0f);
        save (ed, "chop_too_long.png");

        p.setPreChopFromEditor (false);
        reps->setValueNotifyingHost (reps->convertTo0to1 (6.0f));
        ed.advance (2.0f); ed.advance (2.0f);
        expect (p.hasChops(), "the word on screen must be draggable");
        save (ed, "chop_drag.png");

        ed.showPage (0);
        ed.advance (0.2f);
        save (ed, "reverse_live.png");
        for (float scale : { 0.6f, 2.5f }) { ed.setSize ((int) (1000 * scale), (int) (640 * scale)); expect (ed.createComponentSnapshot (ed.getLocalBounds()).isValid()); }
    }
};

static PreChopEngineTests preChopEngineTests;
static PreChopProcessorTests preChopProcessorTests;
static PreChopEditorTests preChopEditorTests;
