// The plug-in processor without a host or an editor (stage 2): a sample loaded in the
// background and handed to the audio thread, MIDI playing it, key and sample-rate changes
// analysing again while it plays, all-notes-off, offline renders that repeat, the project state.

#include "plugin/PluginEditor.h"
#include "plugin/Settings.h"
#include "plugin/PluginProcessor.h"
#include "plugin/PresetWidgets.h"
#include "plugin/RouteWidgets.h"
#include "plugin/SwitchParameter.h"
#include "plugin/SpaceWidgets.h"
#include "plugin/Theme.h"
#include "plugin/TrackStrip.h"
#include "plugin/GrainGlimpse.h"
#include "plugin/Ui.h"
#include "plugin/Layout.h"
#include "plugin/VisualModel.h"
#include "shell/Notice.h"
#include "core/engine/TimeBands.h"
#include "core/engine/SpaceScenes.h"
#include "core/dsp/AttackTune.h"
#include "core/engine/NoiseTune.h"

#include <numeric>
#include <juce_dsp/juce_dsp.h>
#include <juce_events/juce_events.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <thread>
#include <tuple>
#include <vector>

double privateMb();  // (the process's private memory, MB: defined last in the file)
#if JUCE_MAC
// (tests/MacWorkgroup.mm, for testHelpersWorkgroup: outside the tests' namespace, as they are defined.)
juce::AudioWorkgroup gssTestWorkgroup();  // a real audio workgroup, of the tests' own
int gssTestJoinPlain();                   // what a thread that is not real-time gets when it joins one (0: joined)
#endif

namespace
{
int failures = 0;

void check (bool ok, const char* what, int line)
{
    if (! ok)
    {
        std::printf ("FAIL line %d: %s\n", line, what);
        ++failures;
    }
}
#define CHECK(expr) check ((expr), #expr, __LINE__)

constexpr int block = 256;
using Stop = GssAudioProcessor::AnalysisStop;

// Steady partials (A major) and a noise hit every 0.25 s: 4 s, stereo.
juce::AudioBuffer<float> testSample (double sampleRate)
{
    const int n = static_cast<int> (4.0 * sampleRate);
    juce::AudioBuffer<float> audio (2, n);
    juce::Random random (17);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sampleRate;
        const double hit = 0.4 * std::exp (-std::fmod (t, 0.25) / 0.01);
        const double tone = 0.15 * std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * t)
                          + 0.08 * std::sin (2.0 * juce::MathConstants<double>::pi * 554.37 * t);
        audio.setSample (0, i, static_cast<float> (tone + hit * (random.nextFloat() * 2.0f - 1.0f)));
        audio.setSample (1, i, static_cast<float> (0.9 * tone + hit * (random.nextFloat() * 2.0f - 1.0f)));
    }
    return audio;
}

void setParameter (GssAudioProcessor& p, const char* id, float value)
{
    auto* parameter = p.getState().getParameter (id);
    parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
}

// Renders blocks (the test thread is the audio thread), with MIDI at given blocks.
struct Player
{
    GssAudioProcessor& p;
    std::vector<float> left, right;

    void run (int blocks, const std::vector<std::pair<int, juce::MidiMessage>>& events = {})
    {
        juce::AudioBuffer<float> buffer (2, block);
        for (int b = 0; b < blocks; ++b)
        {
            juce::MidiBuffer midi;
            for (const auto& [at, message] : events)
                if (at == b)
                    midi.addEvent (message, 10);
            p.processBlock (buffer, midi);
            left.insert (left.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + block);
            right.insert (right.end(), buffer.getReadPointer (1), buffer.getReadPointer (1) + block);
        }
    }
    double rmsDb (std::size_t from, std::size_t to) const
    {
        double sum = 0.0;
        to = std::min (to, left.size());
        for (std::size_t i = from; i < to; ++i)
            sum += static_cast<double> (left[i]) * left[i] + static_cast<double> (right[i]) * right[i];
        return 10.0 * std::log10 (sum / std::max<std::size_t> (1, 2 * (to - from)) + 1e-30);
    }
    // The strongest frequency (Hz) of the left channel over [from, to), from 30 Hz to 2 kHz.
    double dominantHz (std::size_t from, std::size_t to, double rate) const
    {
        const int order = 15, n = 1 << order;
        juce::dsp::FFT fft (order);
        std::vector<float> data (static_cast<std::size_t> (2 * n), 0.0f);
        for (std::size_t i = from; i < std::min (to, from + static_cast<std::size_t> (n)) && i < left.size(); ++i)
            data[i - from] = left[i] * static_cast<float> (0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * static_cast<double> (i - from) / (to - from)));
        fft.performFrequencyOnlyForwardTransform (data.data());
        int best = 1;
        for (int b = static_cast<int> (30.0 * n / rate); b < static_cast<int> (2000.0 * n / rate); ++b)
            if (data[static_cast<std::size_t> (b)] > data[static_cast<std::size_t> (best)])
                best = b;
        return best * rate / n;
    }
    // The power (dB) at hz in the left channel over [from, to).
    double toneDb (std::size_t from, std::size_t to, double rate, double hz) const
    {
        double re = 0.0, im = 0.0;
        for (std::size_t i = from; i < std::min (to, left.size()); ++i)
        {
            const double a = 2.0 * juce::MathConstants<double>::pi * hz * static_cast<double> (i) / rate;
            re += left[i] * std::cos (a);
            im -= left[i] * std::sin (a);
        }
        const double n = static_cast<double> (std::max<std::size_t> (1, to - from));
        return 10.0 * std::log10 ((re * re + im * im) / (n * n) + 1e-30);
    }
    // The largest step between neighbouring samples over [from, to).
    float largestStep (std::size_t from, std::size_t to) const
    {
        float m = 0.0f;
        for (std::size_t i = std::max<std::size_t> (1, from); i < std::min (to, left.size()); ++i)
            m = std::max (m, std::abs (left[i] - left[i - 1]));
        return m;
    }
    float peak() const
    {
        float m = 0.0f;
        for (std::size_t i = 0; i < left.size(); ++i)
            m = std::max ({ m, std::abs (left[i]), std::abs (right[i]) });
        return m;
    }
    bool finite() const
    {
        return std::all_of (left.begin(), left.end(), [] (float v) { return std::isfinite (v); })
            && std::all_of (right.begin(), right.end(), [] (float v) { return std::isfinite (v); });
    }
};

// Keeps processing (so the audio thread takes the slot) until `builds` slots were built and the
// analysis is idle; false after 60 s.
bool waitForBuilds (GssAudioProcessor& p, int builds)
{
    Player idle { p, {}, {} };
    for (int i = 0; i < 6000; ++i)
    {
        const auto s = p.getStatus();
        if (s.builds >= builds && ! s.busy)
        {
            idle.run (2);  // the hand-over happens at the start of a block
            return true;
        }
        idle.run (1);
        std::this_thread::sleep_for (std::chrono::milliseconds (10));
    }
    return false;
}

void prepare (GssAudioProcessor& p, double rate)
{
    p.setRateAndBufferSizeDetails (rate, block);
    p.prepareToPlay (rate, block);
    // The tests' levels were measured before Auto level (PRODUCT_SPEC §18.6): off unless a test
    // turns it on (testOutputStage does).
    setParameter (p, "loudnessAlign", 0.0f);
}

juce::MidiMessage on (int note, float velocity = 1.0f) { return juce::MidiMessage::noteOn (1, note, velocity); }
juce::MidiMessage off (int note) { return juce::MidiMessage::noteOff (1, note); }

void testPlaying()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    {
        Player silent { p, {}, {} };
        silent.run (40, { { 0, on (69) } });
        CHECK (silent.peak() == 0.0f);  // nothing loaded: silence, the note ignored
        CHECK (! p.getStatus().ready);
    }
    setParameter (p, "keyRoot", 9.0f);  // A major
    p.loadSampleForTests (testSample (44100.0), 44100.0, "test tones");  // converted to 48 kHz
    CHECK (waitForBuilds (p, 1));
    const auto status = p.getStatus();
    std::printf ("  plug-in: %s\n", status.text.toRawUTF8());
    CHECK (status.ready && status.text.startsWith ("Ready"));

    // A note on the root key (A4) for 1 s, then released: sound, then silence after the release.
    Player play { p, {}, {} };
    const int second = static_cast<int> (rate) / block;
    play.run (3 * second, { { 2, on (69) }, { 2 + second, off (69) } });
    const double held = play.rmsDb (static_cast<std::size_t> (0.3 * rate), static_cast<std::size_t> (1.0 * rate));
    const double after = play.rmsDb (static_cast<std::size_t> (2.5 * rate), play.left.size());
    std::printf ("  plug-in: held note %.1f dBFS, 1.5 s after its release %.1f dBFS, peak %.2f\n", held, after, static_cast<double> (play.peak()));
    CHECK (held > -40.0 && after < -100.0);
    CHECK (play.finite() && play.peak() <= 1.0f);
    {
        // The root key (A4) plays the 220 Hz partial where it is; C#5 (two steps up) moves it to C#.
        Player root { p, {}, {} }, up { p, {}, {} };
        root.run (second, { { 0, on (69) } });
        root.run (second / 2, { { 0, off (69) } });
        up.run (second, { { 0, on (73) } });
        up.run (second / 2, { { 0, off (73) } });
        const double hzRoot = root.dominantHz (static_cast<std::size_t> (0.2 * rate), static_cast<std::size_t> (0.95 * rate), rate);
        const double hzUp = up.dominantHz (static_cast<std::size_t> (0.2 * rate), static_cast<std::size_t> (0.95 * rate), rate);
        std::printf ("  plug-in: root key's strongest partial %.1f Hz, two steps up %.1f Hz\n", hzRoot, hzUp);
        CHECK (std::abs (hzRoot - 220.0) < 3.0 && std::abs (hzUp - 277.18) < 4.0);
    }

    // A new key analyses again while a note plays; the replaced slot fades out (no click); the
    // next note plays from the new slot.
    Player during { p, {}, {} };
    during.run (second, { { 0, on (69) } });
    const int buildsBefore = p.getStatus().builds;
    setParameter (p, "keyMode", 1.0f);  // A minor
    const std::size_t swapFrom = during.left.size();
    for (int i = 0; i < 3000 && p.getStatus().builds == buildsBefore; ++i)
    {
        during.run (1);
        std::this_thread::sleep_for (std::chrono::milliseconds (2));
    }
    during.run (second / 4);
    const float steady = during.largestStep (static_cast<std::size_t> (0.3 * rate), static_cast<std::size_t> (0.9 * rate));
    const float swap = during.largestStep (swapFrom, during.left.size());
    std::printf ("  plug-in: the key change while a note sounds: largest step %.3f (steady %.3f)\n", static_cast<double> (swap), static_cast<double> (steady));
    CHECK (p.getStatus().builds > buildsBefore && swap < 1.5f * steady);
    during.run (second, { { 0, off (69) }, { 4, on (72) } });
    CHECK (during.finite());
    CHECK (during.rmsDb (during.left.size() - static_cast<std::size_t> (0.5 * rate), during.left.size()) > -40.0);
    CHECK (p.getStatus().text.contains ("A minor"));

    // All notes off releases the note.
    Player stop { p, {}, {} };
    stop.run (3 * second, { { 0, on (64) }, { second / 2, juce::MidiMessage::allNotesOff (1) } });
    CHECK (stop.rmsDb (static_cast<std::size_t> (2.0 * rate), stop.left.size()) < -100.0);
}

// A key change while a steady tone sounds: the replaced slot fades out, no step in the output
// (on noisy material a hard cut would hide among the noise's own steps).
void testSwapFades()
{
    const double rate = 48000.0;
    juce::AudioBuffer<float> tones (2, static_cast<int> (4.0 * rate));
    for (int i = 0; i < tones.getNumSamples(); ++i)
    {
        const double t = i / rate;
        const auto v = static_cast<float> (0.2 * std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * t)
                                         + 0.1 * std::sin (2.0 * juce::MathConstants<double>::pi * 330.0 * t));
        tones.setSample (0, i, v);
        tones.setSample (1, i, v);
    }
    GssAudioProcessor p;
    prepare (p, rate);
    setParameter (p, "keyRoot", 9.0f);
    setParameter (p, "shape", 0.0f);
    p.loadSampleForTests (tones, rate, "tones");
    CHECK (waitForBuilds (p, 1));
    const int second = static_cast<int> (rate) / block;
    Player play { p, {}, {} };
    play.run (second, { { 0, on (69) } });
    const int before = p.getStatus().builds;
    setParameter (p, "keyMode", 1.0f);
    const std::size_t from = play.left.size();
    for (int i = 0; i < 3000 && p.getStatus().builds == before; ++i)
    {
        play.run (1);
        std::this_thread::sleep_for (std::chrono::milliseconds (2));
    }
    play.run (second / 4);
    const float steady = play.largestStep (static_cast<std::size_t> (0.3 * rate), static_cast<std::size_t> (0.9 * rate));
    const float swap = play.largestStep (from, play.left.size());
    std::printf ("  plug-in: a key change under a steady tone: largest step %.4f (steady %.4f)\n", static_cast<double> (swap), static_cast<double> (steady));
    CHECK (p.getStatus().builds > before && swap < 2.0f * steady);
}

void testOfflineWaits()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    setParameter (p, "keyRoot", 9.0f);
    p.loadSampleForTests (testSample (rate), rate, "test tones");
    Player play { p, {}, {} };  // at once, no waiting
    play.run (static_cast<int> (rate) / block, { { 0, on (69) } });
    const double start = play.rmsDb (static_cast<std::size_t> (0.05 * rate), static_cast<std::size_t> (0.5 * rate));
    std::printf ("  plug-in offline, rendered right after loading: %.1f dBFS in its first half second\n", start);
    CHECK (start > -40.0);
}

void testOfflineRepeats()
{
    const double rate = 48000.0;
    std::vector<float> outs[2];
    for (int k = 0; k < 2; ++k)
    {
        GssAudioProcessor p;
        p.setNonRealtime (true);
        prepare (p, rate);
        setParameter (p, "keyRoot", 9.0f);
        setParameter (p, "shape", 0.5f);
        p.loadSampleForTests (testSample (rate), rate, "test tones");
        CHECK (waitForBuilds (p, 1));
        Player play { p, {}, {} };
        const int second = static_cast<int> (rate) / block;
        play.run (2 * second, { { 0, on (69) }, { second / 2, on (73) }, { second, off (73) } });
        outs[k] = play.left;
    }
    double worst = 0.0;
    for (std::size_t i = 0; i < std::min (outs[0].size(), outs[1].size()); ++i)
        worst = std::max (worst, static_cast<double> (std::abs (outs[0][i] - outs[1][i])));
    std::printf ("  plug-in: two offline renders differ by %.1e\n", worst);
    CHECK (worst == 0.0);
}

// ALL LAYERS' effect masters as targets of the matrix (2026-11-13, ARCHITECTURE 13.18): the
// targets from before keep their numbers and the nine masters follow; every target names a
// parameter. Each master in turn, every effect switched on in every layer: at 0 with a macro at
// 100 % into it at a depth of 100 %, the note plays exactly as with that master set to its top by
// hand (so the matrix moves that master and no other), and for most of them that differs from
// the master at 0; a macro at 0 changes nothing. Two LFOs of random steps at one rate do not
// move as one.
void testFxMasterTargets()
{
    const double rate = 48000.0;
    const char* masters[] { "fxStretchMaster", "fxStripMaster", "fxExciteMaster", "fxDisperseMaster", "fxPrismMaster", "fxRatchetMaster",
                            "fxCrushMaster", "fxZipMaster", "fxJumpMaster" };
    CHECK (juce::String (gssmod::targetId (0)) == "position" && juce::String (gssmod::targetId (gssmod::layerMixB1 + 7)) == "layer8MixB");
    CHECK (gssmod::fxMaster1 == 39 && gssmod::macroTarget1 == 48 && juce::String (gssmod::targetName (gssmod::fxMaster1 + 6)).containsIgnoreCase ("crush"));
    const int half = static_cast<int> (rate) / block / 2;
    int lfosApart = 0, lfoBlocks = 0;
    const auto play = [&] (int master, float value, float macro, bool slot) {
        GssAudioProcessor p;
        p.setNonRealtime (true);
        prepare (p, rate);
        bool named = true;
        for (int t = 0; t < gssmod::numTargets; ++t)
            named = named && p.getState().getParameter (gssmod::targetId (t)) != nullptr;
        for (int i = 0; i < gssmod::numFxMasters; ++i)
            named = named && juce::String (gssmod::targetId (gssmod::fxMaster1 + i)) == masters[i];
        CHECK (named);
        setParameter (p, "keyRoot", 9.0f);
        setParameter (p, "shape", 0.5f);  // (grains and tiles: the glitches are the grains', the material both's)
        for (int k = 1; k <= 8; ++k)
            for (const char* effect : { "Stretch", "Strip", "Excite", "Disperse", "Prism", "Ratchet", "Crush", "Zip", "Jump" })
            {
                const juce::String id = "layer" + juce::String (k) + effect;
                setParameter (p, (id + "On").toRawUTF8(), 1.0f);
                if (juce::String (effect) == "Ratchet" || juce::String (effect) == "Crush" || juce::String (effect) == "Zip" || juce::String (effect) == "Jump")
                    setParameter (p, id.toRawUTF8(), 100.0f);
            }
        setParameter (p, masters[master], value);
        setParameter (p, "macro1", macro);
        if (slot)
        {
            setParameter (p, "mod1Source", static_cast<float> (gssmod::Source::macro1));
            setParameter (p, "mod1Target", static_cast<float> (gssmod::fxMaster1 + master));
            setParameter (p, "mod1Depth", 100.0f);
        }
        for (const char* lfo : { "lfo1", "lfo2" })
        {
            setParameter (p, (juce::String (lfo) + "Shape").toRawUTF8(), static_cast<float> (gssmod::LfoShape::randomSteps));
            setParameter (p, (juce::String (lfo) + "Rate").toRawUTF8(), 8.0f);
            setParameter (p, (juce::String (lfo) + "Retrigger").toRawUTF8(), 0.0f);
        }
        p.loadSampleForTests (testSample (rate), rate, "test tones");
        CHECK (waitForBuilds (p, 1));
        Player player { p, {}, {} };
        for (int b = 0; b < half; ++b)
        {
            player.run (1, b == 0 ? std::vector<std::pair<int, juce::MidiMessage>> { { 0, on (69) } } : std::vector<std::pair<int, juce::MidiMessage>> {});
            lfosApart += p.sourceValue (static_cast<int> (gssmod::Source::lfo1)) != p.sourceValue (static_cast<int> (gssmod::Source::lfo2)) ? 1 : 0;
            ++lfoBlocks;
        }
        auto all = player.left;
        all.insert (all.end(), player.right.begin(), player.right.end());
        return all;
    };
    int moved = 0, heard = 0;
    juce::String notMoved, notHeard;
    for (int e = 0; e < gssmod::numFxMasters; ++e)
    {
        const auto off = play (e, 0.0f, 0.0f, false), top = play (e, 200.0f, 0.0f, false), macroHigh = play (e, 0.0f, 100.0f, true);
        if (macroHigh == top && ! top.empty())
            ++moved;
        else
            notMoved << " " << masters[e];
        if (top != off)
            ++heard;
        else
            notHeard << " " << masters[e];
        if (e == 6)
            CHECK (play (e, 0.0f, 0.0f, true) == off);  // (a macro at 0: nothing)
    }
    std::printf ("  matrix -> ALL LAYERS' masters: a macro at 100 %% plays as the master at its top for %d of 9%s; the top differs from 0 for %d%s; "
                 "two random LFOs at one rate apart in %d of %d blocks\n", moved, notMoved.toRawUTF8(), heard, notHeard.toRawUTF8(), lfosApart, lfoBlocks);
    CHECK (moved == 9 && heard >= 7);
    CHECK (lfosApart > lfoBlocks / 2);
}

// The macros as targets (2026-11-18, docs/art/mod_assign.html; the user: "lfo and env can both
// control the macros"). A macro stands where it is turned to plus what the matrix adds to it, 0..1:
// whatever it holds (its links) and whatever it is routed to follow that; its own parameter stays.
// Any source but a macro can move a macro. A route can be off without being lost; the routes are
// made, turned and taken away by name (source, target) as the interface does.
// (2026-11-19) An LFO's synced rate is a note value of its own parameter (lfoNBeat), slowest to
// fastest, which a macro can hold: turned, it steps through the note values. A project from before
// (the note a choice, lfoNNote, in another order) keeps its note value.
void testLfoSyncSteps()
{
    const double rate = 48000.0;
    // The table: slowest first, each faster than the one before; a value's step (rounded, kept in).
    for (int i = 1; i < gssmod::numSyncSteps; ++i)
        CHECK (gssmod::syncBeats[i] < gssmod::syncBeats[i - 1]);
    CHECK (juce::String (gssmod::syncNames[gssmod::defaultSyncStep]) == "1/4" && gssmod::syncBeats[gssmod::defaultSyncStep] == 1.0);
    CHECK (gssmod::syncStepOf (6.4f) == 6 && gssmod::syncStepOf (6.6f) == 7 && gssmod::syncStepOf (-3.0f) == 0 && gssmod::syncStepOf (99.0f) == gssmod::numSyncSteps - 1
           && gssmod::syncStepOf (std::numeric_limits<float>::quiet_NaN()) == gssmod::defaultSyncStep);
    // The old choices, each the same note value as a step now.
    const double oldBeats[gssmod::oldSyncChoices] { 16.0, 8.0, 4.0, 2.0, 1.0, 0.5, 0.25, 2.0 / 3.0, 1.0 / 3.0, 1.0 / 6.0 };
    for (int c = 0; c < gssmod::oldSyncChoices; ++c)
        CHECK (std::abs (gssmod::syncBeats[gssmod::syncStepOfOldChoice[c]] - oldBeats[c]) < 1.0e-12);

    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "test tones");  // (the clocks run once there is an instrument)
    CHECK (waitForBuilds (p, 1));
    auto* beat = p.getState().getParameter ("lfo1Beat");
    CHECK (beat != nullptr && p.getState().getParameter ("lfo1Note") == nullptr);
    if (beat == nullptr)
        return;
    CHECK (beat->getCurrentValueAsText() == "1/4" && beat->getText (beat->convertTo0to1 (9.0f), 0) == "1/16"
           && std::abs (beat->getValueForText ("1/8T") - beat->convertTo0to1 (8.0f)) < 1.0e-6f);
    CHECK (p.macroCanHold ("lfo1Beat"));
    // Heard through a route LFO 1 -> macro 3 (a sine about 50 %): its cycles a second at 120 BPM.
    using Source = gssmod::Source;
    CHECK (p.addRoute (static_cast<int> (Source::lfo1), gssmod::macroTarget1 + 2, 0.5f) == 0);
    setParameter (p, "macro3", 50.0f);
    setParameter (p, "lfo1Sync", 1.0f);
    Player player { p, {}, {} };
    const auto cyclesASecond = [&] {
        const int blocks = static_cast<int> (2.0 * rate) / block;
        int ups = 0;
        float before = p.macroNow (2);
        player.run (1);
        before = p.macroNow (2);
        for (int b = 0; b < blocks; ++b)
        {
            player.run (1);
            const float now = p.macroNow (2);
            ups += before < 0.5f && now >= 0.5f ? 1 : 0;
            before = now;
        }
        return ups / 2.0;
    };
    const double quarter = cyclesASecond();
    setParameter (p, "lfo1Beat", 9.0f);
    const double sixteenth = cyclesASecond();
    // Macro 4 holds it from 1/4 to 1/16: at 0, 50 and 100 % a quarter, an eighth and a sixteenth.
    CHECK (p.linkMacro (3, "lfo1Beat", beat->convertTo0to1 (5.0f), beat->convertTo0to1 (9.0f)));
    setParameter (p, "macro4", 0.0f);
    const double held0 = cyclesASecond();
    setParameter (p, "macro4", 50.0f);
    const double held50 = cyclesASecond();
    setParameter (p, "macro4", 100.0f);
    const double held100 = cyclesASecond();
    std::printf ("  LFO sync steps: 1/4 %.1f, 1/16 %.1f cycles/s; macro 4 holding it at 0 / 50 / 100 %%: %.1f / %.1f / %.1f\n", quarter, sixteenth, held0, held50, held100);
    const auto about = [] (double got, double want) { return std::abs (got - want) <= 0.5; };
    CHECK (about (quarter, 2.0) && about (sixteenth, 8.0) && about (held0, 2.0) && about (held50, 4.0) && about (held100, 8.0));
    CHECK (std::abs (p.getState().getRawParameterValue ("lfo1Beat")->load() - 9.0f) < 1.0e-6f);  // (its own value stays)

    // A project from before: LFO 1 at the old 1/16 (choice 6), LFO 2 at the old 1/8T (choice 8),
    // LFO 3 without one (its default); the old nodes go.
    auto tree = GssAudioProcessor().getState().copyState();
    for (const char* id : { "lfo1Beat", "lfo2Beat", "lfo3Beat" })
        tree.removeChild (tree.getChildWithProperty ("id", id), nullptr);
    tree.appendChild (juce::ValueTree ("PARAM", { { "id", "lfo1Note" }, { "value", 6.0f } }), nullptr);
    tree.appendChild (juce::ValueTree ("PARAM", { { "id", "lfo2Note" }, { "value", 8.0f } }), nullptr);
    juce::MemoryBlock old;
    juce::AudioProcessor::copyXmlToBinary (*tree.createXml(), old);
    GssAudioProcessor q;
    prepare (q, rate);
    setParameter (q, "lfo3Beat", 0.0f);
    q.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
    const auto qRaw = [&] (const char* id) { return q.getState().getRawParameterValue (id)->load(); };
    CHECK (std::abs (qRaw ("lfo1Beat") - 9.0f) < 1.0e-6f && std::abs (qRaw ("lfo2Beat") - 8.0f) < 1.0e-6f
           && std::abs (qRaw ("lfo3Beat") - static_cast<float> (gssmod::defaultSyncStep)) < 1.0e-6f);
    CHECK (! q.getState().copyState().getChildWithProperty ("id", "lfo1Note").isValid());

    // The MOD page: one Rate knob at a time, in Hz or (Sync) the note value; the shown one links.
    p.setEditorFolds (0x7f);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    const auto find = [&] (const juce::String& id) -> juce::Component* {
        juce::Component* found = nullptr;
        const std::function<void (juce::Component&)> walk = [&] (juce::Component& c) {
            for (auto* child : c.getChildren())
            {
                if (found == nullptr && child->getComponentID() == id)
                    found = child;
                walk (*child);
            }
        };
        walk (*editor);
        return found;
    };
    const auto shown = [&] (juce::Component* c) {
        if (c == nullptr)
            return false;
        for (; c != nullptr && c != editor.get(); c = c->getParentComponent())
            if (! c->isVisible())
                return false;
        return true;
    };
    const auto settle = [&] {
        for (int i = 0; i < 12; ++i)
            e->refreshNow();
    };
    e->showPage (2);
    settle();
    CHECK (shown (find ("lfo1Beat")) && ! shown (find ("lfo1Rate")) && shown (find ("lfo2Rate")) && ! shown (find ("lfo2Beat")));
    setParameter (p, "lfo1Sync", 0.0f);
    settle();
    CHECK (shown (find ("lfo1Rate")) && ! shown (find ("lfo1Beat")));
    if (auto* knob = dynamic_cast<juce::Slider*> (find ("lfo2Beat")))
        CHECK (knob->getTextFromValue (7.0) == "1/8");
    e->setLinkingForTests (5);
    e->linkGesture ("lfo2Beat", { 0.2f, 0.8f });
    e->setLinkingForTests (-1);
    CHECK (p.macroHolding ("lfo2Beat") == 5);
}

void testMacroTargets()
{
    const double rate = 48000.0;
    using Source = gssmod::Source;
    const int wheel = static_cast<int> (Source::modWheel), lfo1 = static_cast<int> (Source::lfo1), macro1 = static_cast<int> (Source::macro1);
    const int toMacro3 = gssmod::macroTarget1 + 2;
    CHECK (gssmod::macroTarget1 == 48 && gssmod::numTargets == 56);
    CHECK (juce::String (gssmod::targetId (gssmod::macroTarget1)) == "macro1" && juce::String (gssmod::targetId (toMacro3)) == "macro3"
           && juce::String (gssmod::targetId (gssmod::numTargets - 1)) == "macro8" && juce::String (gssmod::targetName (toMacro3)) == "Macro 3");
    CHECK (gssmod::isMacroTarget (toMacro3) && ! gssmod::isMacroTarget (gssmod::fxMaster1) && gssmod::isMacroSource (macro1 + 7) && ! gssmod::isMacroSource (wheel));
    CHECK (gssmod::bipolar (lfo1) && gssmod::bipolar (static_cast<int> (Source::key)) && gssmod::bipolar (static_cast<int> (Source::pitchBend)) && ! gssmod::bipolar (wheel)
           && ! gssmod::bipolar (static_cast<int> (Source::env1)));
    CHECK (GssAudioProcessor::canRoute (lfo1, toMacro3) && GssAudioProcessor::canRoute (static_cast<int> (Source::env2), gssmod::macroTarget1 + 7)
           && GssAudioProcessor::canRoute (macro1, gssmod::position) && ! GssAudioProcessor::canRoute (macro1 + 1, toMacro3) && ! GssAudioProcessor::canRoute (0, toMacro3)
           && ! GssAudioProcessor::canRoute (lfo1, gssmod::numTargets) && ! GssAudioProcessor::canRoute (lfo1, -1));
    const auto near = [] (float a, float b) { return std::abs (a - b) < 2.0e-3f; };
    const auto cc = [] (int value) { return juce::MidiMessage::controllerEvent (1, 1, value); };

    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "test tones");
    CHECK (waitForBuilds (p, 1));
    const auto raw = [&] (const char* id) { return p.getState().getRawParameterValue (id)->load(); };
    Player player { p, {}, {} };
    // The routes, by name.
    CHECK (p.routes().empty() && p.routeFor (wheel, toMacro3) == -1);
    const int slot = p.addRoute (wheel, toMacro3, 0.5f);
    CHECK (slot == 0 && p.routeFor (wheel, toMacro3) == 0 && near (raw ("mod1Depth"), 50.0f) && juce::roundToInt (raw ("mod1Target")) == toMacro3
           && juce::roundToInt (raw ("mod1Source")) == wheel);
    CHECK (p.addRoute (wheel, toMacro3, 0.25f) == 0 && near (raw ("mod1Depth"), 25.0f));   // (the same two: its depth)
    p.setRouteDepth (slot, 0.5f);
    CHECK (p.addRoute (macro1, toMacro3, 1.0f) == -1 && p.routes().size() == 1);          // (a macro does not move a macro)
    CHECK (p.routes().front().slot == 0 && p.routes().front().source == wheel && p.routes().front().target == toMacro3 && near (p.routes().front().depth, 0.5f)
           && p.routes().front().on);
    // Macro 3 at 20 %, the wheel up: at 70 %; its parameter as it was; what it holds and what it is
    // routed to, with it.
    setParameter (p, "macro3", 20.0f);
    CHECK (p.linkMacro (2, "filterCutoff", 0.2f, 0.8f));
    const int toWidth = p.addRoute (macro1 + 2, gssmod::width, 0.5f);
    CHECK (toWidth == 1);
    player.run (2);
    CHECK (near (p.macroNow (2), 0.2f) && near (p.sourceValue (macro1 + 2), 0.2f) && near (p.targetOffset (gssmod::width), 0.1f));
    auto* cutoff = p.getState().getParameter ("filterCutoff");
    CHECK (near (cutoff->convertTo0to1 (p.valueHeard ("filterCutoff")), 0.2f + 0.6f * 0.2f));
    player.run (2, { { 0, cc (127) } });
    CHECK (near (p.macroNow (2), 0.7f) && near (raw ("macro3"), 20.0f) && near (p.sourceValue (macro1 + 2), 0.7f) && near (p.targetOffset (gssmod::width), 0.35f));
    CHECK (near (cutoff->convertTo0to1 (p.valueHeard ("filterCutoff")), 0.2f + 0.6f * 0.7f));
    CHECK (near (p.macroNow (1), 0.0f) && near (p.macroNow (3), 0.0f));
    // ... never past its ends.
    p.setRouteDepth (slot, 1.0f);
    player.run (1);
    CHECK (near (p.macroNow (2), 1.0f));
    p.setRouteDepth (slot, -1.0f);
    player.run (1);
    CHECK (near (p.macroNow (2), 0.0f));
    p.setRouteDepth (slot, 0.5f);
    // A macro's route to a macro, set as a project from elsewhere might have it: nothing.
    setParameter (p, "macro1", 100.0f);
    setParameter (p, "mod5Source", static_cast<float> (macro1));
    setParameter (p, "mod5Target", static_cast<float> (toMacro3));
    setParameter (p, "mod5Depth", -100.0f);
    player.run (1);
    CHECK (near (p.macroNow (2), 0.7f) && near (p.macroNow (0), 1.0f));
    p.removeRoute (4);
    CHECK (juce::roundToInt (raw ("mod5Source")) == 0 && near (raw ("mod5Depth"), 0.0f));
    // The route off: the macro where it is turned to; on again; kept with the project and in a preset.
    CHECK (p.routeOn (slot));
    p.setRouteOn (slot, false);
    player.run (1);
    CHECK (! p.routeOn (slot) && ! p.routes().front().on && near (p.macroNow (2), 0.2f) && near (p.targetOffset (gssmod::width), 0.1f));
    juce::MemoryBlock project;
    p.getStateInformation (project);
    const auto presetFile = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (juce::String ("gss_macro_targets") + GssAudioProcessor::presetExtension);
    juce::String error;
    CHECK (p.savePreset (presetFile, false, error));
    {
        GssAudioProcessor q;
        prepare (q, rate);
        CHECK (q.routeOn (0));
        q.setStateInformation (project.getData(), static_cast<int> (project.getSize()));
        CHECK (! q.routeOn (0) && q.routeOn (1) && q.routes().size() == 2 && q.routeFor (wheel, toMacro3) == 0);
        GssAudioProcessor r;
        prepare (r, rate);
        CHECK (r.loadPreset (presetFile, error) && ! r.routeOn (0) && r.routeOn (1) && r.routes().size() == 2);
        // (one that says nothing of it: all on)
        GssAudioProcessor fresh;
        prepare (fresh, rate);
        juce::MemoryBlock plain;
        fresh.getStateInformation (plain);
        q.setStateInformation (plain.getData(), static_cast<int> (plain.getSize()));
        CHECK (q.routeOn (0) && q.routes().empty());
    }
    presetFile.deleteFile();
    p.setRouteOn (slot, true);
    player.run (1);
    CHECK (near (p.macroNow (2), 0.7f));
    // Taken away: its slot free and on for the next; sixteen and no more.
    p.setRouteOn (slot, false);
    p.removeRoute (slot);
    CHECK (p.routeFor (wheel, toMacro3) == -1 && p.routeOn (slot) && p.routes().size() == 1 && p.routes().front().slot == 1);
    player.run (1);
    CHECK (near (p.macroNow (2), 0.2f));
    CHECK (p.addRoute (lfo1, toMacro3, 0.3f) == 0);   // (the first free)
    for (int t = 0; t < 14; ++t)
        CHECK (p.addRoute (lfo1 + 1, t, 0.1f) == 2 + t);
    CHECK (p.routes().size() == 16 && p.addRoute (lfo1 + 2, gssmod::position, 0.1f) == -1 && p.addRoute (lfo1 + 1, 3, 0.2f) == 5);
    for (int k = 2; k < 16; ++k)
        p.removeRoute (k);
    CHECK (p.routes().size() == 2);
    // An LFO on the macro: it swings, block by block, about where it is turned to.
    setParameter (p, "macro3", 50.0f);
    setParameter (p, "lfo1Rate", 3.0f);
    setParameter (p, "lfo1Retrigger", 0.0f);
    float low = 1.0f, high = 0.0f;
    for (int b = 0; b < static_cast<int> (rate) / block; ++b)
    {
        player.run (1);
        low = std::min (low, p.macroNow (2));
        high = std::max (high, p.macroNow (2));
    }
    CHECK (low < 0.25f && low > 0.19f && high > 0.75f && high < 0.81f && near (raw ("macro3"), 50.0f));

    // Heard: a macro holding the cutoff, moved by the wheel, plays as the macro turned there by hand.
    const auto play = [&] (float macro, bool route, int wheelAt) {
        GssAudioProcessor q;
        q.setNonRealtime (true);
        prepare (q, rate);
        setParameter (q, "keyRoot", 9.0f);
        setParameter (q, "filterType", 1.0f);
        CHECK (q.linkMacro (2, "filterCutoff", 0.05f, 1.0f));
        setParameter (q, "macro3", macro);
        if (route)
            CHECK (q.addRoute (wheel, toMacro3, 0.5f) == 0);
        q.loadSampleForTests (testSample (rate), rate, "test tones");
        CHECK (waitForBuilds (q, 1));
        Player pl { q, {}, {} };
        pl.run (static_cast<int> (rate) / block / 2, { { 0, cc (wheelAt) }, { 0, on (69) } });
        return pl.rmsDb (pl.left.size() / 2, pl.left.size());
    };
    const double closed = play (20.0f, false, 0), byHand = play (70.0f, false, 0), byWheel = play (20.0f, true, 127), wheelDown = play (20.0f, true, 0);
    std::printf ("  a macro on the cutoff: at 20 %% %.1f dB, at 70 %% by hand %.1f dB, at 20 %% with the wheel adding 50 %% %.1f dB, the wheel down %.1f dB\n", closed, byHand,
                 byWheel, wheelDown);
    CHECK (std::abs (byWheel - byHand) < 0.3 && std::abs (wheelDown - closed) < 0.3 && byHand - closed > 3.0);
}

// Routing in the interface (2026-11-18, docs/art/mod_assign.html): every source has a plus key;
// pressed, the band and a small knob by every control shown that it can move (the macros among
// them, on MOD and on MAIN); that knob turned makes the route, turned to nothing and let go takes
// it away; the route's small knob stands by its source, its row in the list (a lamp: off and on; a
// cross); a moved control wears where the routes take it and where it is; asked, it lists them;
// the macros' values say where they stand; a macro being linked and a source being routed give way
// to each other.
void testRouting()
{
    const double rate = 48000.0;
    using Source = gssmod::Source;
    const int lfo2 = static_cast<int> (Source::lfo2), wheel = static_cast<int> (Source::modWheel), env1 = static_cast<int> (Source::env1);
    const int toMacro3 = gssmod::macroTarget1 + 2;
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    p.setEditorMode (0);
    p.setEditorFolds (0x7f & ~3);  // (MAIN: the layers and each grain folded, its macros open)
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    const auto settle = [&] {
        for (int i = 0; i < 14; ++i)
            e->refreshNow();
    };
    const auto find = [&] (const juce::String& id) -> juce::Component* {
        juce::Component* found = nullptr;
        const std::function<void (juce::Component&)> walk = [&] (juce::Component& c) {
            for (auto* child : c.getChildren())
            {
                if (found == nullptr && child->getComponentID() == id)
                    found = child;
                walk (*child);
            }
        };
        walk (*editor);
        return found;
    };
    const auto shown = [&] (juce::Component* c) {
        if (c == nullptr)
            return false;
        for (; c != nullptr && c != editor.get(); c = c->getParentComponent())
            if (! c->isVisible())
                return false;
        return true;
    };
    const auto has = [] (const std::vector<int>& in, int what) { return std::find (in.begin(), in.end(), what) != in.end(); };
    const auto press = [&] (juce::Component* c) {
        if (auto* b = dynamic_cast<juce::Button*> (c))
            b->triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        settle();
    };
    e->showPage (2);
    settle();
    // A plus key a source; the list empty and saying so.
    for (const Source s : { Source::lfo1, Source::lfo2, Source::lfo3, Source::lfo4, Source::env1, Source::env2, Source::velocity, Source::modWheel, Source::aftertouch,
                            Source::key, Source::pitchBend })
        CHECK (shown (find ("routePlus" + juce::String (static_cast<int> (s)))));
    CHECK (find ("routePlus" + juce::String (static_cast<int> (Source::macro1))) == nullptr);
    CHECK (shown (find ("routesHint")) && e->armedSource() == 0 && ! shown (find ("linkBanner")));
    if (auto* count = dynamic_cast<juce::Label*> (find ("routesCount")))
        CHECK (count->getText() == "0 / 16");
    else
        CHECK (false);
    // LFO 2 taken up: the band; on MOD the macros can be moved, nothing of MAIN's (not shown).
    press (find ("routePlus" + juce::String (lfo2)));
    CHECK (e->armedSource() == lfo2 && shown (find ("linkBanner")) && e->linkBannerSaid().contains ("Routing") && e->linkBannerSaid().contains ("LFO 2")
           && e->linkBannerSaid().contains ("0 / 16"));
    auto targets = e->routeAnchorTargets();
    bool macrosThere = true;
    for (int m = 0; m < 8; ++m)
        macrosThere = macrosThere && has (targets, gssmod::macroTarget1 + m);
    CHECK (macrosThere && ! has (targets, gssmod::position) && ! has (targets, gssmod::filterCutoff));
    // Its small knob by macro 3, turned: the route; its knob by LFO 2; its row; the band's count.
    e->turnRouteKnobForTests (lfo2, toMacro3, 0.4f, false);
    settle();
    CHECK (p.routeFor (lfo2, toMacro3) == 0 && std::abs (p.routes().front().depth - 0.4f) < 1.0e-3f && e->routeKnobsByForTests (lfo2) == 1 && e->linkBannerSaid().contains ("1 / 16"));
    e->turnRouteKnobForTests (lfo2, toMacro3, -0.25f, true);
    settle();
    CHECK (p.routes().size() == 1 && std::abs (p.routes().front().depth + 0.25f) < 1.0e-3f);
    auto* source1 = dynamic_cast<juce::Label*> (find ("route1Source"));
    auto* target1 = dynamic_cast<juce::Label*> (find ("route1Target"));
    auto* lamp1 = dynamic_cast<juce::Button*> (find ("route1On"));
    CHECK (source1 != nullptr && target1 != nullptr && lamp1 != nullptr);
    if (source1 == nullptr || target1 == nullptr || lamp1 == nullptr)
        return;
    CHECK (shown (source1) && source1->getText() == "LFO 2" && target1->getText() == "Macro 3" && lamp1->getToggleState() && ! shown (find ("routesHint")));
    // ... turned to nothing and let go: no route.
    e->turnRouteKnobForTests (lfo2, toMacro3, 0.0f, false);
    CHECK (p.routes().size() == 1);
    e->turnRouteKnobForTests (lfo2, toMacro3, 0.0f, true);
    settle();
    CHECK (p.routes().empty() && e->routeKnobsByForTests (lfo2) == 0 && shown (find ("routesHint")));
    e->turnRouteKnobForTests (lfo2, toMacro3, 0.0f, true);   // (never made: nothing)
    CHECK (p.routes().empty());
    e->turnRouteKnobForTests (lfo2, toMacro3, 0.3f, true);
    // MAIN while it is taken up: its knobs that can be moved and its macros; not the envelope's.
    e->showPage (0);
    settle();
    targets = e->routeAnchorTargets();
    CHECK (shown (find ("linkBanner")) && has (targets, gssmod::position) && has (targets, gssmod::speed) && has (targets, gssmod::spray) && has (targets, gssmod::density)
           && has (targets, gssmod::grainLength) && has (targets, gssmod::snap) && has (targets, toMacro3) && has (targets, gssmod::mixB));
    CHECK (std::count (targets.begin(), targets.end(), toMacro3) == 1);
    e->turnRouteKnobForTests (lfo2, gssmod::density, 0.2f, true);
    CHECK (p.routeFor (lfo2, gssmod::density) == 1);
    // Done (the band's key): put down; the top bar's own again.
    press (find ("linkBanner") != nullptr ? find ("linkBanner")->getChildComponent (1) : nullptr);
    CHECK (e->armedSource() == 0 && ! shown (find ("linkBanner")));
    // A macro linked and a source routed: one at a time.
    e->armForTests (env1);
    settle();
    CHECK (e->armedSource() == env1);
    e->setLinkingForTests (2);
    settle();
    CHECK (e->armedSource() == 0 && e->linkingMacro() == 2 && e->linkBannerSaid().contains ("Linking"));
    e->armForTests (wheel);
    settle();
    CHECK (e->armedSource() == wheel && e->linkingMacro() == -1 && e->linkBannerSaid().contains ("Mod wheel"));
    e->armForTests (static_cast<int> (Source::macro1));   // (not one that is routed so)
    CHECK (e->armedSource() == 0);
    // The wheel on macro 3 too: with the wheel up, the macro's knobs say where it stands, and wear
    // from where it is turned to as far as the routes take it.
    setParameter (p, "macro3", 20.0f);
    setParameter (p, "lfo2Rate", 0.01f);
    p.removeRoute (p.routeFor (lfo2, toMacro3));
    e->turnRouteKnobForTests (wheel, toMacro3, 0.5f, true);
    e->showPage (2);
    Player player { p, {}, {} };
    player.run (2, { { 0, juce::MidiMessage::controllerEvent (1, 1, 127) } });
    settle();
    auto worn = e->routeShownForTests (toMacro3);
    CHECK (std::abs (worn[0] - 0.2f) < 0.01f && std::abs (worn[1] - 0.7f) < 0.01f && std::abs (worn[2] - 0.7f) < 0.01f);
    CHECK (e->routeShownForTests (gssmod::macroTarget1)[0] < 0.0f);
    if (auto* macro3 = dynamic_cast<juce::Slider*> (find ("macro3")))
    {
        const auto said = macro3->getTextFromValue (macro3->getValue());
        CHECK (said.contains ("20") && said.contains ("70") && said.contains (juce::String (juce::CharPointer_UTF8 ("\xe2\x86\x92"))));
        if (auto* macro4 = dynamic_cast<juce::Slider*> (find ("macro4")))
            CHECK (! macro4->getTextFromValue (macro4->getValue()).contains (juce::String (juce::CharPointer_UTF8 ("\xe2\x86\x92"))));
    }
    else
        CHECK (false);
    // Its row's lamp: off, the macro where it is turned to and its knob bare; on again.
    auto* lampOfWheel = dynamic_cast<juce::Button*> (find ("route" + juce::String (p.routeFor (wheel, toMacro3) + 1) + "On"));
    CHECK (lampOfWheel != nullptr && shown (lampOfWheel));
    press (lampOfWheel);
    player.run (1);
    settle();
    CHECK (! p.routeOn (p.routeFor (wheel, toMacro3)) && e->routeShownForTests (toMacro3)[0] < 0.0f);
    press (lampOfWheel);
    player.run (1);
    settle();
    CHECK (p.routeOn (p.routeFor (wheel, toMacro3)) && std::abs (e->routeShownForTests (toMacro3)[2] - 0.7f) < 0.01f);
    // Asked (the right button on its knob): the tray, a row a route; its lamp, its cross.
    CHECK (e->routeTrayRowsForTests() == -1);
    e->armForTests (0);
    e->turnRouteKnobForTests (env1, toMacro3, 0.3f, true);
    settle();
    e->askControlForTests ("macro3");
    settle();
    CHECK (e->routeTrayRowsForTests() == 2 && e->routeTraySaidForTests().contains ("Macro 3"));
    e->pressRouteTrayForTests (1, false);
    settle();
    CHECK (! p.routeOn (p.routeFor (env1, toMacro3)) && e->routeTrayRowsForTests() == 2);
    e->pressRouteTrayForTests (1, true);
    settle();
    CHECK (p.routeFor (env1, toMacro3) == -1 && e->routeTrayRowsForTests() == 1);
    // The right button on a knob itself: the tray; held and dragged, the knob does not turn.
    const auto raw = [&] (const char* id) { return p.getState().getRawParameterValue (id)->load(); };
    e->armForTests (lfo2);
    e->armForTests (0);
    settle();
    CHECK (e->routeTrayRowsForTests() == -1);
    if (auto* knob = dynamic_cast<juce::Slider*> (find ("macro3")))
    {
        const auto event = [&] (juce::Point<float> at, juce::ModifierKeys mods, bool dragged) {
            const auto now = juce::Time::getCurrentTime();
            return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, knob, knob, now, { 20.0f, 20.0f }, now, 1, dragged);
        };
        // (a real turn first: the slider remembers where its last drag left off)
        const juce::ModifierKeys leftButton (juce::ModifierKeys::leftButtonModifier), rightButton (juce::ModifierKeys::rightButtonModifier);
        knob->mouseDown (event ({ 20.0f, 20.0f }, leftButton, false));
        knob->mouseDrag (event ({ 20.0f, 4.0f }, leftButton, true));
        knob->mouseUp (event ({ 20.0f, 4.0f }, juce::ModifierKeys(), true));
        const float turnedTo = raw ("macro3");
        CHECK (std::abs (turnedTo - 20.0f) > 0.5f);
        knob->mouseDown (event ({ 20.0f, 20.0f }, rightButton, false));
        knob->mouseDrag (event ({ 20.0f, 60.0f }, rightButton, true));
        knob->mouseUp (event ({ 20.0f, 60.0f }, juce::ModifierKeys(), true));
        settle();
        CHECK (std::abs (raw ("macro3") - turnedTo) < 1.0e-3f && e->routeTrayRowsForTests() == 1);
        setParameter (p, "macro3", 20.0f);
    }
    else
        CHECK (false);
    // (one nothing moves: said so; one that cannot be routed to and no macro holds: no tray)
    e->askControlForTests ("macro5");
    settle();
    CHECK (e->routeTrayRowsForTests() == 0 && e->routeTraySaidForTests().contains ("Macro 5"));
    e->armForTests (lfo2);   // (a source taken up: the tray gone)
    settle();
    CHECK (e->routeTrayRowsForTests() == -1);
    e->armForTests (0);
    e->askControlForTests ("lfo1Rate");
    settle();
    CHECK (e->routeTrayRowsForTests() == -1);
    // A row's cross: the route gone. The sixteen in use: one more is refused, and the band says so.
    const int densitySlot = p.routeFor (lfo2, gssmod::density);
    CHECK (densitySlot >= 0);
    p.setRouteOn (densitySlot, false);   // (off, then taken away: its slot on again for the next)
    press (find ("mod" + juce::String (densitySlot + 1) + "Depth") != nullptr
               ? find ("mod" + juce::String (densitySlot + 1) + "Depth")->getParentComponent()->findChildWithID ("routeRemove" + juce::String (densitySlot + 1))
               : nullptr);
    CHECK (p.routeFor (lfo2, gssmod::density) == -1 && p.routeOn (densitySlot));
    for (int t = 0; p.routes().size() < 16 && t < gssmod::numTargets; ++t)
        p.addRoute (lfo2, t, 0.1f);
    CHECK (p.routes().size() == 16);
    e->armForTests (env1);
    e->turnRouteKnobForTests (env1, gssmod::macroTarget1 + 7, 0.5f, true);
    settle();
    CHECK (p.routes().size() == 16 && p.routeFor (env1, gssmod::macroTarget1 + 7) == -1 && e->linkBannerSaid().containsIgnoreCase ("sixteen") && e->linkBannerSaid().contains ("16 / 16"));
    CHECK (e->routeKnobsByForTests (lfo2) >= 3 && e->routeKnobsByForTests (lfo2) <= 5);
    e->armForTests (0);
    // The simple mode: nothing to take up; the macros still wear what moves them.
    for (const auto& r : p.routes())
        if (r.source == lfo2)
            p.removeRoute (r.slot);
    struct Back
    {
        ~Back() { gss::settings::file().deleteFile(); }
    } back;
    e->setMode (true);
    settle();
    player.run (1);
    settle();
    e->armForTests (lfo2);
    CHECK (e->armedSource() == 0 && ! shown (find ("routePlus" + juce::String (lfo2))));
    {
        const auto simpleTargets = e->routeAnchorTargets();
        std::printf ("  routing, the simple mode: %d controls a route can move shown, macro 3 among them %d; it wears %.2f .. %.2f, now %.2f; routes %d\n",
                     static_cast<int> (simpleTargets.size()), static_cast<int> (has (simpleTargets, toMacro3)), e->routeShownForTests (toMacro3)[0],
                     e->routeShownForTests (toMacro3)[1], e->routeShownForTests (toMacro3)[2], static_cast<int> (p.routes().size()));
    }
    // (the simple mode's first opening gave this new instance the starter macros: macro 3 stands where Density did)
    const float turnedTo = p.getState().getParameter ("macro3")->getValue();
    CHECK (has (e->routeAnchorTargets(), toMacro3) && std::abs (e->routeShownForTests (toMacro3)[0] - turnedTo) < 0.01f
           && std::abs (e->routeShownForTests (toMacro3)[2] - std::min (1.0f, turnedTo + 0.5f)) < 0.01f);
}

// The presets in the interface (2026-11-18, docs/art/presets_ui.html): the top bar's slot (the whole
// preset's name; a mark once a control has been turned by hand, not by automation; its arrows the
// one before and the next); the panel in the page's place: this sound kept under a name (no dialog),
// a name there already asked once more, what goes wrong said there; a row loaded; renamed, deleted;
// the other three kinds as tabs (the built-in ones listed with the user's); MOD's macro key opens
// its tab, a page's tab closes the panel; the name and the mark kept with the project.
// (2026-11-19) The presets' four folders side by side (Whole, Space, FX, Macros), each kind its own
// extension; files from before put in place once (moved, renamed, nothing overwritten), the old
// extensions still listed and loaded, one entry a name.
void testPresetFolders()
{
    using Part = GssAudioProcessor::Part;
    const double rate = 48000.0;
    CHECK (juce::String (GssAudioProcessor::presetExtension) == ".tynpreset" && juce::String (GssAudioProcessor::partExtension (Part::space)) == ".tynspace"
           && juce::String (GssAudioProcessor::partExtension (Part::fx)) == ".tynfx" && juce::String (GssAudioProcessor::partExtension (Part::macros)) == ".tynmacro");
    CHECK (GssAudioProcessor::presetPattern() == "*.tynpreset;*.gsspreset" && GssAudioProcessor::partPattern (Part::fx) == "*.tynfx;*.tynpart");
    const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_plugin_tests_preset_folders");
    root.deleteRecursively();
    root.createDirectory();
    struct Back
    {
        juce::File root;
        ~Back()
        {
            GssAudioProcessor::setPresetFolderForTests ({});
            GssAudioProcessor::tidyOldPresetFiles = false;
            root.deleteRecursively();
        }
    } back { root };
    GssAudioProcessor p;
    prepare (p, rate);
    juce::String error;
    // The layout from before, written as it was: whole presets loose in the root, the parts ".tynpart".
    for (const char* f : { "Space", "FX", "Macros" })
        root.getChildFile (f).createDirectory();
    setParameter (p, "layer2Pan", 30.0f);
    CHECK (p.savePreset (root.getChildFile ("Pad.gsspreset"), false, error) && p.savePreset (root.getChildFile ("Twice.gsspreset"), false, error));
    root.getChildFile ("Whole").createDirectory();
    root.getChildFile ("Whole").getChildFile ("Twice.tynpreset").replaceWithText ("the one there already");
    CHECK (p.savePart (Part::space, root.getChildFile ("Space").getChildFile ("Room.tynpart"), error)
           && p.savePart (Part::fx, root.getChildFile ("FX").getChildFile ("Crush.tynpart"), error)
           && p.savePart (Part::macros, root.getChildFile ("Macros").getChildFile ("Set.tynpart"), error));
    root.getChildFile ("Whole").getChildFile ("Both.gsspreset").replaceWithText ("x");
    root.getChildFile ("Whole").getChildFile ("Both.tynpreset").replaceWithText ("x");
    // Off (as for every other test): nothing moved.
    GssAudioProcessor::setPresetFolderForTests (root);
    CHECK (GssAudioProcessor::defaultPresetFolder() == root.getChildFile ("Whole") && root.getChildFile ("Pad.gsspreset").existsAsFile());
    // On: put in place the first time the root is asked for.
    GssAudioProcessor::tidyOldPresetFiles = true;
    GssAudioProcessor::setPresetFolderForTests (root);
    const auto whole = GssAudioProcessor::defaultPresetFolder();
    CHECK (whole.getChildFile ("Pad.tynpreset").existsAsFile() && ! root.getChildFile ("Pad.gsspreset").existsAsFile());
    CHECK (! root.getChildFile ("Twice.gsspreset").existsAsFile() && whole.getChildFile ("Twice.tynpreset").loadFileAsString() == "the one there already"
           && whole.getChildFile ("Twice (old).tynpreset").existsAsFile());
    CHECK (GssAudioProcessor::partFolder (Part::space).getChildFile ("Room.tynspace").existsAsFile() && GssAudioProcessor::partFolder (Part::fx).getChildFile ("Crush.tynfx").existsAsFile()
           && GssAudioProcessor::partFolder (Part::macros).getChildFile ("Set.tynmacro").existsAsFile()
           && GssAudioProcessor::partFolder (Part::space).findChildFiles (juce::File::findFiles, false, "*.tynpart").isEmpty());
    // Listed: one entry a name (its own extension first), the old extension too.
    int fromOld = -1;
    juce::String names;
    for (const auto& f : GssAudioProcessor::presetsToOffer (whole, GssAudioProcessor::legacyPresetFolder(), fromOld))
        names << f.getFileName() << " ";
    CHECK (names == "Both.tynpreset Pad.tynpreset Twice (old).tynpreset Twice.tynpreset " && fromOld == 0);
    root.getChildFile ("FX").getChildFile ("Old.tynpart").replaceWithText ("x");
    names = {};
    for (const auto& f : GssAudioProcessor::partFiles (Part::fx))
        names << f.getFileName() << " ";
    CHECK (names == "Crush.tynfx Old.tynpart ");
    // Each loads as what it is.
    setParameter (p, "layer2Pan", -50.0f);
    CHECK (p.loadPreset (whole.getChildFile ("Pad.tynpreset"), error) && std::abs (p.getState().getRawParameterValue ("layer2Pan")->load() - 30.0f) < 0.05f);
    CHECK (p.loadPart (Part::space, GssAudioProcessor::partFolder (Part::space).getChildFile ("Room.tynspace"), error));
    CHECK (! p.loadPart (Part::space, GssAudioProcessor::partFolder (Part::fx).getChildFile ("Crush.tynfx"), error));
    std::printf ("  preset folders: Whole / Space / FX / Macros, .tynpreset .tynspace .tynfx .tynmacro; the old files moved and renamed (a name there already: \"(old)\")\n");
}

// (2026-11-23) Position on the hits: Position picks a hit, the playheads start at its beginning
// (with Speed 0 they stay there); jumps on the beat by note values; a project from before keeps
// its beats.
void testPositionOnHits()
{
    const double rate = 48000.0;
    const double starts[] { 0.2, 0.7, 1.2, 1.7 };
    juce::AudioBuffer<float> audio (2, static_cast<int> (2.0 * rate));
    audio.clear();
    std::uint32_t noise = 777u;
    for (const double at : starts)
        for (int i = 0; i < static_cast<int> (0.35 * rate) && static_cast<int> (at * rate) + i < audio.getNumSamples(); ++i)
        {
            noise = noise * 1664525u + 1013904223u;
            const double t = i / rate;
            const double click = i < static_cast<int> (0.003 * rate) ? 0.6 * (static_cast<double> (noise >> 8) / 8388608.0 - 1.0) : 0.0;
            const float v = static_cast<float> (click + 0.5 * std::exp (-t / 0.08) * std::sin (2.0 * juce::MathConstants<double>::pi * 55.0 * t));
            audio.setSample (0, static_cast<int> (at * rate) + i, v);
            audio.setSample (1, static_cast<int> (at * rate) + i, v);
        }
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (audio, rate, "hits");
    CHECK (waitForBuilds (p, 1));
    setParameter (p, "speed", 0.0f);
    setParameter (p, "loop", 0.0f);
    const auto startAt = [&] (float position, bool onHits) {
        setParameter (p, "position", position);
        setParameter (p, "positionHits", onHits ? 1.0f : 0.0f);
        Player play { p, {}, {} };
        play.run (8, { { 0, on (57) } });
        const double at = p.getPlayheads().main;
        play.run (40, { { 0, off (57) } });
        return at;
    };
    const double off50 = startAt (50.0f, false), on50 = startAt (50.0f, true), on95 = startAt (95.0f, true), on5 = startAt (5.0f, true), on36 = startAt (36.0f, true);
    std::printf ("  position on hits: 50 %% off %.3f s, on %.3f; 95 %% %.3f; 5 %% %.3f; 36 %% %.3f (hits at 0.2 0.7 1.2 1.7)\n", off50, on50, on95, on5, on36);
    CHECK (std::abs (off50 - 1.0) < 0.02 && std::abs (on50 - 0.7) < 0.02 && std::abs (on95 - 1.7) < 0.02 && std::abs (on5 - 0.2) < 0.02 && std::abs (on36 - 0.7) < 0.02);
    // While a note sounds: Position moved into the next hit, from that hit's beginning.
    {
        setParameter (p, "position", 40.0f);
        setParameter (p, "speed", 1.0f);
        Player play { p, {}, {} };
        play.run (8, { { 0, on (57) } });
        play.run (static_cast<int> (0.2 * rate) / block);  // (0.2 s into the hit at 0.7)
        setParameter (p, "position", 65.0f);              // (1.3 s: the hit at 1.2)
        double nearest = 10.0;
        for (int k = 0; k < 30; ++k)
        {
            play.run (2);
            nearest = std::min (nearest, std::abs (p.getPlayheads().main - 1.2));
        }
        std::printf ("  moved to the next hit while sounding: the playhead within %.3f s of its beginning\n", nearest);
        CHECK (nearest < 0.05);
        play.run (40, { { 0, off (57) } });
    }
    // Speed 1, no jump: the note comes to the next hit (1.2 s) and starts its own (0.7) again.
    {
        setParameter (p, "position", 50.0f);
        Player play { p, {}, {} };
        play.run (4, { { 0, on (57) } });
        double furthest = 0.0;
        for (int k = 0; k < static_cast<int> (2.0 * rate) / block; ++k)
        {
            play.run (1);
            furthest = std::max (furthest, p.getPlayheads().main);
        }
        std::printf ("  a note on the hit at 0.7 s, 2 s at Speed 1: the playhead at most %.3f s (the next hit at 1.2)\n", furthest);
        CHECK (furthest > 1.0 && furthest < 1.25);
        play.run (40, { { 0, off (57) } });
    }
    // A clip moved to 0.5 s and trimmed to start at 0.6 s of the sample: its hits on the timeline
    // 0.6, 1.1, 1.6 (the one at 0.2 trimmed away); Position before the clip: its first.
    {
        setParameter (p, "speed", 0.0f);
        p.setClip (GssAudioProcessor::slotA, { 0.5, -1.0, 0.6, -1.0, false });
        const double before = startAt (10.0f, true), inside = startAt (75.0f, true);  // (of 1.9 s: 0.19, 1.43)
        std::printf ("  a clip moved and trimmed: Position before it %.3f s, inside %.3f (its hits at 0.6 1.1 1.6)\n", before, inside);
        CHECK (std::abs (before - 0.6) < 0.02 && std::abs (inside - 1.1) < 0.02);
        p.setClip (GssAudioProcessor::slotA, {});
        setParameter (p, "speed", 1.0f);
    }
    // Jump on the beat every 1/8 (0.25 s at 120 bpm): the hit struck again, never far into it.
    setParameter (p, "position", 50.0f);
    setParameter (p, "beatJump", 1.0f);
    setParameter (p, "beatJumpEvery", 4.0f);
    CHECK (p.getState().getParameter ("beatJumpEvery")->getCurrentValueAsText() == "1/8");
    {
        Player play { p, {}, {} };
        play.run (4, { { 0, on (57) } });
        double furthest = 0.0;
        for (int k = 0; k < static_cast<int> (2.0 * rate) / block; ++k)
        {
            play.run (1);
            furthest = std::max (furthest, p.getPlayheads().main);
        }
        std::printf ("  jump every 1/8 on the hit at 0.7 s: the playhead at most %.3f s in 2 s\n", furthest);
        CHECK (furthest > 0.8 && furthest < 0.7 + 0.25 + 0.1);
        play.run (40, { { 0, off (57) } });
    }
    setParameter (p, "beatJump", 0.0f);
    // A project from before: "Jump every (beats)" at 2 is "2 beats"; none: the default (4 beats).
    for (const bool had : { true, false })
    {
        auto tree = GssAudioProcessor().getState().copyState();
        tree.removeChild (tree.getChildWithProperty ("id", "beatJumpEvery"), nullptr);
        if (had)
            tree.appendChild (juce::ValueTree ("PARAM", { { "id", "beatJumpBeats" }, { "value", 2.0f } }), nullptr);
        juce::MemoryBlock old;
        juce::AudioProcessor::copyXmlToBinary (*tree.createXml(), old);
        GssAudioProcessor q;
        prepare (q, rate);
        setParameter (q, "beatJumpEvery", 0.0f);
        q.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
        CHECK (q.getState().getParameter ("beatJumpEvery")->getCurrentValueAsText() == (had ? "2 beats" : "4 beats"));
        CHECK (! q.getState().copyState().getChildWithProperty ("id", "beatJumpBeats").isValid());
    }
}

// (2026-11-25, the user: "can it be like Pitchmap?") Snap to the chord: a tone on A (its partials A,
// E, C#) under a chord of Bb D F sent to the chord input: its E goes to F, its C# to D (the switch
// off: they stay); a chord changed mid-note heard within a few frames.
void testSnapToChord()
{
    const double rate = 48000.0;
    juce::AudioBuffer<float> audio (2, static_cast<int> (13.0 * rate));
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        double v = 0.0;
        for (int h = 1; h <= 8; ++h)
            v += 0.2 / h * std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * h * i / rate + h);
        audio.setSample (0, i, static_cast<float> (v));
        audio.setSample (1, i, static_cast<float> (v));
    }
    GssAudioProcessor p;
    prepare (p, rate);
    setParameter (p, "keyRoot", 9.0f);  // (A major: the tone as it is, nothing aligned)
    setParameter (p, "keyMode", 0.0f);
    p.loadSampleForTests (audio, rate, "tone A");
    CHECK (waitForBuilds (p, 1));
    setParameter (p, "speed", 0.0f);
    setParameter (p, "position", 40.0f);
    setParameter (p, "snap", 100.0f);
    setParameter (p, "chordChannel", 2.0f);
    // A frequency's level (dB) in x over [t0, t1) s: a Goertzel at hz, both channels.
    const auto level = [rate] (const std::vector<float>& l, const std::vector<float>& r, std::size_t from, double t0, double t1, double hz) {
        const auto a = from + static_cast<std::size_t> (t0 * rate), b = std::min (l.size(), from + static_cast<std::size_t> (t1 * rate));
        const double w = 2.0 * std::cos (2.0 * juce::MathConstants<double>::pi * hz / rate);
        double total = 0.0;
        for (const auto* x : { &l, &r })
        {
            double s1 = 0.0, s2 = 0.0;
            for (std::size_t i = a; i < b; ++i)
            {
                const double win = 0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * static_cast<double> (i - a) / static_cast<double> (b - a));
                const double s0 = (*x)[i] * win + w * s1 - s2;
                s2 = s1;
                s1 = s0;
            }
            total += s1 * s1 + s2 * s2 - w * s1 * s2;
        }
        return 10.0 * std::log10 (total + 1.0e-30);
    };
    const auto chordOn = [] (std::initializer_list<int> notes) {
        std::vector<std::pair<int, juce::MidiMessage>> events;
        for (const int n : notes)
            events.push_back ({ 0, juce::MidiMessage::noteOn (2, n, 0.8f) });
        return events;
    };
    const auto chordOff = [] (std::initializer_list<int> notes) {
        std::vector<std::pair<int, juce::MidiMessage>> events;
        for (const int n : notes)
            events.push_back ({ 0, juce::MidiMessage::noteOff (2, n) });
        return events;
    };
    struct Heard
    {
        double e = 0.0, f = 0.0, cs = 0.0, d = 0.0;
    };
    const auto hear = [&] (bool toChord) {
        setParameter (p, "snapToChord", toChord ? 1.0f : 0.0f);
        Player play { p, {}, {} };
        play.run (4, chordOn ({ 58, 62, 65 }));  // (Bb3 D4 F4)
        const std::size_t from = play.left.size();
        play.run (static_cast<int> (1.5 * rate) / block, { { 0, on (69) } });
        Heard h { level (play.left, play.right, from, 0.6, 1.4, 659.26), level (play.left, play.right, from, 0.6, 1.4, 698.46),
                  level (play.left, play.right, from, 0.6, 1.4, 1108.73), level (play.left, play.right, from, 0.6, 1.4, 1174.66) };
        play.run (40, { { 0, off (69) } });
        play.run (4, chordOff ({ 58, 62, 65 }));
        return h;
    };
    const Heard keyOnly = hear (false), pulled = hear (true);
    std::printf ("  snap to chord (Bb D F over A): off E %.1f / F %.1f dB, C# %.1f / D %.1f; on E %.1f / F %.1f, C# %.1f / D %.1f\n", keyOnly.e, keyOnly.f, keyOnly.cs, keyOnly.d, pulled.e,
                 pulled.f, pulled.cs, pulled.d);
    CHECK (keyOnly.e > keyOnly.f + 10.0 && keyOnly.cs > keyOnly.d + 10.0 && pulled.f > pulled.e + 10.0 && pulled.d > pulled.cs + 10.0);
    // The chord changed mid-note (Bb D F to A C# E: E back to E): how soon E is back on top; still,
    // then at moving playheads up to the fastest (from 0.65 s: the tone 13 s long).
    for (const double speed : { 0.0, 0.1, 0.25, 0.5, 1.0, 1.5, 2.5, 4.0 })
    {
        setParameter (p, "speed", static_cast<float> (speed));
        setParameter (p, "position", speed > 0.0 ? 5.0f : 40.0f);
        setParameter (p, "snapToChord", 1.0f);
        Player play { p, {}, {} };
        play.run (4, chordOn ({ 58, 62, 65 }));
        const std::size_t from = play.left.size();
        play.run (static_cast<int> (1.0 * rate) / block - 20, { { 0, on (69) } });
        auto change = chordOff ({ 58, 62, 65 });
        for (auto& e : chordOn ({ 57, 61, 64 }))
            change.push_back (e);
        // (the blocks' times around the change: the frames rendered again cost something)
        double slowest = 0.0, steady = 0.0;
        for (int k = 0; k < 20; ++k)
        {
            const auto t0 = juce::Time::getHighResolutionTicks();
            play.run (1);
            steady = std::max (steady, juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0));
        }
        for (int k = 0; k < static_cast<int> (2.0 * rate) / block; ++k)
        {
            const auto t0 = juce::Time::getHighResolutionTicks();
            play.run (1, k == 0 ? change : std::vector<std::pair<int, juce::MidiMessage>> {});
            slowest = std::max (slowest, juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0));
        }
        double heardAfter = -1.0;
        for (double t = 0.0; t < 1.95; t += 0.01)
            if (level (play.left, play.right, from, 1.0 + t, 1.0 + t + 0.04, 659.26) > level (play.left, play.right, from, 1.0 + t, 1.0 + t + 0.04, 698.46) + 6.0)
            {
                heardAfter = t;
                break;
            }
        play.run (40, { { 0, off (69) } });
        play.run (4, chordOff ({ 57, 61, 64 }));
        const double eBefore = level (play.left, play.right, from, 0.7, 0.95, 659.26), fBefore = level (play.left, play.right, from, 0.7, 0.95, 698.46);
        std::printf ("  snap to chord: the chord changed mid-note, speed %.2f: before E %.1f / F %.1f dB; heard after %.0f ms; slowest block %.2f ms (before %.2f)\n", speed, eBefore, fBefore,
                     heardAfter * 1000.0, slowest * 1000.0, steady * 1000.0);
        const double eAfter = level (play.left, play.right, from, 1.3, 1.7, 659.26), fAfter = level (play.left, play.right, from, 1.3, 1.7, 698.46);
        CHECK (fBefore > eBefore + 10.0 && eAfter > fAfter + 10.0 && heardAfter >= 0.0 && heardAfter < 0.1);
    }
    // (printed only) The work it costs where there is most to render again: six layers, each with
    // the prism's three copies on the chord, at Speed 1.
    {
        setParameter (p, "speed", 1.0f);
        setParameter (p, "position", 5.0f);
        setParameter (p, "layers", 6.0f);
        for (int k = 1; k <= 6; ++k)
        {
            setParameter (p, ("layer" + juce::String (k) + "PrismOn").toRawUTF8(), 1.0f);
            auto* prism = dynamic_cast<juce::AudioParameterChoice*> (p.getState().getParameter ("layer" + juce::String (k) + "Prism"));
            CHECK (prism != nullptr && prism->choices.contains ("Chord"));
            if (prism != nullptr)
                *prism = prism->choices.indexOf ("Chord");
            setParameter (p, ("layer" + juce::String (k) + "PrismAmount").toRawUTF8(), 100.0f);
        }
        Player play { p, {}, {} };
        for (int i = 0; i < 3000 && (p.getStatus().busy || ! p.upToDateForTests()); ++i)  // (six layers: built again)
        {
            play.run (1);
            std::this_thread::sleep_for (std::chrono::milliseconds (10));
        }
        CHECK (p.upToDateForTests());
        play.run (4, chordOn ({ 58, 62, 65 }));
        play.run (static_cast<int> (1.0 * rate) / block, { { 0, on (69) } });
        const auto timed = [&] (int blocks, const std::vector<std::pair<int, juce::MidiMessage>>& first) {
            double slowest = 0.0, total = 0.0;
            for (int k = 0; k < blocks; ++k)
            {
                const auto t0 = juce::Time::getHighResolutionTicks();
                play.run (1, k == 0 ? first : std::vector<std::pair<int, juce::MidiMessage>> {});
                const double took = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0);
                slowest = std::max (slowest, took);
                total += took;
            }
            return std::pair { slowest, total / blocks };
        };
        const auto steady = timed (40, {});
        auto change = chordOff ({ 58, 62, 65 });
        for (auto& e : chordOn ({ 57, 61, 64 }))
            change.push_back (e);
        const auto changed = timed (40, change);
        std::printf ("  snap to chord, six layers with prism copies at Speed 1: a block %.2f ms (slowest %.2f) steady; %.2f (slowest %.2f) in the 0.2 s after a change; the block lasts %.2f ms\n",
                     steady.second * 1000.0, steady.first * 1000.0, changed.second * 1000.0, changed.first * 1000.0, 1000.0 * block / rate);
        play.run (40, { { 0, off (69) } });
        play.run (4, chordOff ({ 57, 61, 64 }));
    }
    setParameter (p, "speed", 0.0f);
}

// (2026-11-26, the user: "even Noise snap at full hardly follows the MIDI in; more obvious, the
// attacks into key too") Tune noise: a sample of noise alone, then one of clicks alone (its attacks),
// played on A in A major with B-flat D F sent to the chord input, To chord on: the chord's notes
// (A B-flat D F, in every octave) against the notes between them (C C# E G G#), averaged over
// three octaves and several windows. Tune noise off: about level; at full: the chord's notes far
// above. Both engines (Shape 0.15: the grains; 0.75: the spectral tiles too).
void testNoiseTune()
{
    const double rate = 48000.0;
    // The attacks' bank alone: white noise in, the chord's notes against the others.
    {
        gss::dsp::AttackTune bank;
        bank.prepare (rate);
        bank.set (1.0f, static_cast<std::uint16_t> ((1u << 9) | (1u << 10) | (1u << 2) | (1u << 5)));
        std::vector<float> l (static_cast<std::size_t> (2.0 * rate)), r (l.size());
        std::uint32_t noise = 77u;
        for (std::size_t i = 0; i < l.size(); ++i)
        {
            noise = noise * 1664525u + 1013904223u;
            l[i] = r[i] = 0.3f * (static_cast<float> (noise >> 8) / 8388608.0f - 1.0f);
        }
        double inPower = 0.0, outPower = 0.0;
        for (const float x : l)
            inPower += static_cast<double> (x) * x;
        const auto t0 = juce::Time::getHighResolutionTicks();
        for (std::size_t at = 0; at < l.size(); at += 256)
            bank.process (l.data() + at, r.data() + at, static_cast<int> (std::min<std::size_t> (256, l.size() - at)));
        const double took = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0);
        std::printf ("  tune noise, the attacks' bank: %.2f ms a second of stereo (a part of a voice, four notes a chord)\n", 1000.0 * took / 2.0);
        for (const float x : l)
            outPower += static_cast<double> (x) * x;
        const auto at = [&] (double hz) {
            // (a Goertzel over the second half, Hann)
            const std::size_t a = l.size() / 2, b = l.size();
            const double w = 2.0 * std::cos (2.0 * juce::MathConstants<double>::pi * hz / rate);
            double s1 = 0.0, s2 = 0.0;
            for (std::size_t i = a; i < b; ++i)
            {
                const double win = 0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * static_cast<double> (i - a) / static_cast<double> (b - a));
                const double s0 = l[i] * win + w * s1 - s2;
                s2 = s1;
                s1 = s0;
            }
            return s1 * s1 + s2 * s2 - w * s1 * s2;
        };
        double on = 0.0, off = 0.0;
        for (const int note : { 57, 58, 62, 65, 69, 70, 74, 77, 81, 82, 86, 89 })
            on += at (440.0 * std::exp2 ((note - 69) / 12.0));
        for (const int note : { 60, 61, 64, 67, 72, 73, 76, 79, 84, 85, 88, 91 })
            off += at (440.0 * std::exp2 ((note - 69) / 12.0));
        std::printf ("  tune noise, the attacks' bank on white noise: the chord's notes %.1f dB over the others; out %.1f dB of in\n",
                     10.0 * std::log10 (on / off), 10.0 * std::log10 (outPower / inPower));
        CHECK (on > 30.0 * off && outPower > 0.25 * inPower && outPower < 4.0 * inPower);
    }

    // The comb's cost on the audio thread: other notes (a chord change), another strength.
    {
        gss::noisetune::Comb comb;
        comb.prepare (2049, rate / 4096.0);
        std::vector<float> mask (2049);
        const auto t0 = juce::Time::getHighResolutionTicks();
        for (int i = 0; i < 100; ++i)
            comb.setNotes (static_cast<std::uint16_t> (i % 2 == 0 ? 0x0425 : 0x0891));
        const auto t1 = juce::Time::getHighResolutionTicks();
        for (int i = 0; i < 100; ++i)
            comb.blend (mask.data(), 0.01f * static_cast<float> (i % 100 + 1));
        const auto t2 = juce::Time::getHighResolutionTicks();
        std::printf ("  tune noise, the comb (2049 bins): other notes %.1f us, another strength %.1f us\n",
                     1.0e4 * juce::Time::highResolutionTicksToSeconds (t1 - t0), 1.0e4 * juce::Time::highResolutionTicksToSeconds (t2 - t1));
    }
    const auto noiseSample = [rate] (bool clicks) {
        juce::AudioBuffer<float> audio (2, static_cast<int> (6.0 * rate));
        std::uint32_t noise = 4711u;
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            noise = noise * 1664525u + 1013904223u;
            const double white = static_cast<double> (noise >> 8) / 8388608.0 - 1.0;
            const double t = i / rate;
            const double v = clicks ? 0.8 * white * std::exp (-std::fmod (t, 0.125) / 0.004) : 0.25 * white;
            audio.setSample (0, i, static_cast<float> (v));
            audio.setSample (1, i, static_cast<float> (v));
        }
        return audio;
    };
    const auto power = [rate] (const std::vector<float>& l, std::size_t a, std::size_t b, double hz) {
        const double w = 2.0 * std::cos (2.0 * juce::MathConstants<double>::pi * hz / rate);
        double s1 = 0.0, s2 = 0.0;
        for (std::size_t i = a; i < b; ++i)
        {
            const double win = 0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * static_cast<double> (i - a) / static_cast<double> (b - a));
            const double s0 = l[i] * win + w * s1 - s2;
            s2 = s1;
            s1 = s0;
        }
        return std::max (0.0, s1 * s1 + s2 * s2 - w * s1 * s2);  // (2026-11-28: next to nothing can round below 0 (the Mac's), and its log was nan)
    };
    for (const bool clicks : { false, true })
    {
        GssAudioProcessor p;
        p.setNonRealtime (true);  // (2026-11-28: the tiles in time; the Mac runner in real time had them late, untuned)
        prepare (p, rate);
        setParameter (p, "keyRoot", 9.0f);
        setParameter (p, "keyMode", 0.0f);
        p.loadSampleForTests (noiseSample (clicks), rate, clicks ? "clicks" : "noise");
        CHECK (waitForBuilds (p, 1));
        setParameter (p, "speed", 1.0f);
        setParameter (p, "position", 10.0f);
        setParameter (p, "snap", 100.0f);
        setParameter (p, "chordChannel", 2.0f);
        setParameter (p, "snapToChord", 1.0f);
        for (const float shape : { 0.15f, 0.75f })
        {
            setParameter (p, "shape", shape);
            double ratio[2] {}, level[2] {};
            for (const int tuned : { 0, 1 })
            {
                setParameter (p, "noiseTune", tuned != 0 ? 100.0f : 0.0f);
                Player play { p, {}, {} };
                play.run (4, { { 0, juce::MidiMessage::noteOn (2, 58, 0.8f) }, { 1, juce::MidiMessage::noteOn (2, 62, 0.8f) }, { 2, juce::MidiMessage::noteOn (2, 65, 0.8f) } });
                const std::size_t from = play.left.size();
                play.run (static_cast<int> (2.5 * rate) / block, { { 0, on (69) } });
                double onP = 0.0, offP = 0.0;
                for (int w = 0; w < 4; ++w)
                {
                    const std::size_t a = from + static_cast<std::size_t> ((0.5 + 0.5 * w) * rate), b = a + static_cast<std::size_t> (0.5 * rate);
                    for (const int note : { 57, 58, 62, 65, 69, 70, 74, 77, 81, 82, 86, 89 })
                        onP += power (play.left, a, b, 440.0 * std::exp2 ((note - 69) / 12.0)) + power (play.right, a, b, 440.0 * std::exp2 ((note - 69) / 12.0));
                    for (const int note : { 60, 61, 64, 67, 72, 73, 76, 79, 84, 85, 88, 91 })
                        offP += power (play.left, a, b, 440.0 * std::exp2 ((note - 69) / 12.0)) + power (play.right, a, b, 440.0 * std::exp2 ((note - 69) / 12.0));
                }
                ratio[tuned] = 10.0 * std::log10 ((onP + 1.0e-30) / (offP + 1.0e-30));
                level[tuned] = play.rmsDb (from + static_cast<std::size_t> (0.5 * rate), from + static_cast<std::size_t> (2.5 * rate));
                play.run (40, { { 0, off (69) } });
                play.run (4, { { 0, juce::MidiMessage::noteOff (2, 58) }, { 0, juce::MidiMessage::noteOff (2, 62) }, { 0, juce::MidiMessage::noteOff (2, 65) } });
            }
            std::printf ("  tune noise, %s, shape %.2f: the chord's notes over the others %.1f dB off, %.1f dB at full; level %.1f / %.1f dB\n",
                         clicks ? "clicks" : "noise", shape, ratio[0], ratio[1], level[0], level[1]);
            CHECK (std::abs (ratio[0]) < 8.0 && ratio[1] > ratio[0] + 12.0 && std::abs (level[1] - level[0]) < 3.0);  // (off: To chord pulls the noise's own pitched bits a little)
        }
    }
}

// (2026-11-25, the user: "Still and Spectrum, Fade and Rewind: hardly a difference"; each grain's own
// going, its envelope leaning with it) The scenes through the plug-in, a note held 2.5 s: Fade's
// grains rising at once and dying away slowly, Rewind's swelling slowly and stopping at once (the
// skew of the level's changes: positive, negative); Spectrum much wider than Still, its lows to
// the left and its highs to the right.
void testSceneGestures()
{
    const double rate = 48000.0;
    juce::AudioBuffer<float> audio (2, static_cast<int> (3.0 * rate));
    std::uint32_t noise = 4242u;
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        double v = 0.0;
        for (int h = 1; h <= 40; ++h)
            v += 0.25 / h * std::sin (2.0 * juce::MathConstants<double>::pi * 110.0 * h * i / rate + h);
        noise = noise * 1664525u + 1013904223u;
        v += 0.02 * (static_cast<double> (noise >> 8) / 8388608.0 - 1.0);
        audio.setSample (0, i, static_cast<float> (v));
        audio.setSample (1, i, static_cast<float> (v));
    }
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (audio, rate, "harmonics");
    CHECK (waitForBuilds (p, 1));
    setParameter (p, "speed", 0.0f);
    setParameter (p, "position", 30.0f);
    const auto apply = [&p] (int index) {
        const auto scene = gss::spaceScene (index, 6);
        for (int k = 0; k < 6; ++k)
        {
            const auto i = static_cast<std::size_t> (k);
            const juce::String id = "layer" + juce::String (k + 1);
            setParameter (p, (id + "Pan").toRawUTF8(), scene.places[i].x * 100.0f);
            setParameter (p, (id + "Distance").toRawUTF8(), scene.places[i].z * 100.0f);
            setParameter (p, (id + "Spread").toRawUTF8(), scene.places[i].spread * 100.0f);
            setParameter (p, (id + "Motion").toRawUTF8(), static_cast<float> (scene.motions[i].kind));
            setParameter (p, (id + "Flow").toRawUTF8(), static_cast<float> (scene.motions[i].flow));
            setParameter (p, (id + "MotionAmount").toRawUTF8(), scene.motions[i].amount * 100.0f);
            setParameter (p, (id + "Clock").toRawUTF8(), static_cast<float> (scene.motions[i].clock));
        }
        setParameter (p, "motionStagger", scene.stagger * 100.0f);
        return juce::String (scene.name);
    };
    struct Heard
    {
        double earlyHigh = 0.0, lateHigh = 0.0, side = 0.0, lowLeft = 0.0, highRight = 0.0, rise = 0.0;
    };
    const auto hear = [&] (int index) {
        apply (index);
        Player play { p, {}, {} };
        play.run (8);
        const std::size_t from = play.left.size();
        play.run (static_cast<int> (2.5 * rate) / block, { { 0, on (57) } });
        play.run (40, { { 0, off (57) } });
        // (a one-pole low-pass at 800 Hz: the lows; what it leaves: the highs)
        const double k = 1.0 - std::exp (-2.0 * juce::MathConstants<double>::pi * 800.0 / rate);
        double ll = 0.0, lr = 0.0;
        std::vector<double> highL, highR, lowL, lowR;
        for (std::size_t i = from; i < play.left.size(); ++i)
        {
            ll += k * (play.left[i] - ll);
            lr += k * (play.right[i] - lr);
            lowL.push_back (ll);
            lowR.push_back (lr);
            highL.push_back (play.left[i] - ll);
            highR.push_back (play.right[i] - lr);
        }
        const auto db = [&] (const std::vector<double>& a, const std::vector<double>& b, double t0, double t1) {
            const auto i0 = static_cast<std::size_t> (t0 * rate), i1 = std::min (a.size(), static_cast<std::size_t> (t1 * rate));
            double e = 0.0;
            for (std::size_t i = i0; i < i1; ++i)
                e += a[i] * a[i] + b[i] * b[i];
            return 10.0 * std::log10 (e / std::max<double> (1.0, static_cast<double> (i1 - i0)) + 1.0e-20);
        };
        Heard h;
        h.earlyHigh = db (highL, highR, 0.05, 0.3);
        h.lateHigh = db (highL, highR, 1.7, 2.4);
        double side = 0.0, mid = 0.0, lowL2 = 0.0, lowR2 = 0.0, highL2 = 0.0, highR2 = 0.0;
        for (std::size_t i = static_cast<std::size_t> (0.5 * rate); i < highL.size() && i < static_cast<std::size_t> (2.4 * rate); ++i)
        {
            const double l = lowL[i] + highL[i], r = lowR[i] + highR[i];
            side += (l - r) * (l - r);
            mid += (l + r) * (l + r);
            lowL2 += lowL[i] * lowL[i];
            lowR2 += lowR[i] * lowR[i];
            highL2 += highL[i] * highL[i];
            highR2 += highR[i] * highR[i];
        }
        h.side = side / std::max (mid, 1.0e-20);
        {
            // (how the level moves: its 10 ms steps' skew; quick rises and slow falls, positive)
            std::vector<double> level;
            const auto step = static_cast<std::size_t> (0.01 * rate);  // (longer than the tone's period)
            for (std::size_t i = static_cast<std::size_t> (0.3 * rate); i + step < highL.size() && i < static_cast<std::size_t> (2.4 * rate); i += step)
            {
                double e = 0.0;
                for (std::size_t j = i; j < i + step; ++j)
                {
                    const double l = lowL[j] + highL[j], r = lowR[j] + highR[j];
                    e += l * l + r * r;
                }
                level.push_back (std::sqrt (e / static_cast<double> (step)));
            }
            double m2 = 0.0, m3 = 0.0;
            for (std::size_t i = 1; i < level.size(); ++i)
            {
                const double d = level[i] - level[i - 1];
                m2 += d * d;
                m3 += d * d * d;
            }
            const double n = static_cast<double> (std::max<std::size_t> (1, level.size() - 1));
            h.rise = m2 > 0.0 ? (m3 / n) / std::pow (m2 / n, 1.5) : 0.0;
        }
        h.lowLeft = 10.0 * std::log10 ((lowL2 + 1.0e-20) / (lowR2 + 1.0e-20));
        h.highRight = 10.0 * std::log10 ((highR2 + 1.0e-20) / (highL2 + 1.0e-20));
        return h;
    };
    // (Spectrum as the grains are by default: split into bands, a shape above 0)
    const Heard still = hear (0), spectrum = hear (5), bloom = hear (7);
    // (each grain's own going heard where a grain can be heard: long ones, few at once, grains alone)
    setParameter (p, "density", 1.0f);
    setParameter (p, "grainLength", 3.0f);
    setParameter (p, "shape", 0.0f);
    const Heard stillLong = hear (0), fade = hear (8), rewind = hear (9);
    std::printf ("  scenes, the level's changes' skew (quick rises, slow falls: positive): Still %+.2f, Fade %+.2f, Rewind %+.2f\n", stillLong.rise, fade.rise,
                 rewind.rise);
    std::printf ("  scenes, the sides' share: Still %.3f, Spectrum %.3f, Bloom %.3f; Spectrum's lows %+.1f dB to the left, highs %+.1f dB to the right\n",
                 still.side, spectrum.side, bloom.side, spectrum.lowLeft, spectrum.highRight);
    CHECK (fade.rise > stillLong.rise + 0.5 && rewind.rise < stillLong.rise - 0.5 && fade.rise - rewind.rise > 1.5);
    CHECK (spectrum.side > still.side + 0.1 && spectrum.lowLeft > 3.0 && spectrum.highRight > 3.0);
}

// (2026-11-25) A click on the spectrum with a macro on Position turns the macro (as near as its
// range reaches); a new sound keeps the tracks and the song's key, the rest as new; the layers off
// from the bottom and the top.
void testNewSoundAndWindows()
{
    const double rate = 48000.0;
    juce::AudioBuffer<float> audio (2, static_cast<int> (3.0 * rate));
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        double v = 0.0;
        for (int h = 1; h <= 12; ++h)
            v += 0.15 / h * std::sin (2.0 * juce::MathConstants<double>::pi * 110.0 * h * i / rate + h);
        audio.setSample (0, i, static_cast<float> (v));
        audio.setSample (1, i, static_cast<float> (v));
    }
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (audio, rate, "tone");
    CHECK (waitForBuilds (p, 1));
    // The layers' window: all off from either side is silence; half from the top, quieter.
    const auto level = [&] (float lowOff, float highOff) {
        setParameter (p, "layersLowOff", lowOff);
        setParameter (p, "layersHighOff", highOff);
        Player play { p, {}, {} };
        play.run (static_cast<int> (1.0 * rate) / block, { { 0, on (57) } });
        const double db = play.rmsDb (static_cast<std::size_t> (0.5 * rate), static_cast<std::size_t> (0.95 * rate));
        play.run (40, { { 0, off (57) } });
        return db;
    };
    const double all = level (0.0f, 0.0f), half = level (0.0f, 50.0f), noneTop = level (0.0f, 100.0f), noneBottom = level (100.0f, 0.0f);
    std::printf ("  the layers' window: all %.1f dB, the top half off %.1f, all off from the top %.1f, from the bottom %.1f\n", all, half, noneTop, noneBottom);
    CHECK (all > -40.0 && half < all - 0.5 && noneTop < -90.0 && noneBottom < -90.0);
    setParameter (p, "layersLowOff", 0.0f);
    setParameter (p, "layersHighOff", 0.0f);
    // A new sound: the tracks' settings and the key kept, the rest as new, the starter macros.
    setParameter (p, "shape", 0.8f);
    setParameter (p, "mixB", 40.0f);
    setParameter (p, "layer2Pan", 60.0f);
    setParameter (p, "layer3PrismOn", 1.0f);
    const float keyBefore = p.getState().getRawParameterValue ("keyRoot")->load();
    p.setMacroName (2, "Mine");
    p.linkMacro (2, "filterCutoff", 0.0f, 0.5f);
    p.newSound();
    const auto raw = [&p] (const char* id) { return p.getState().getRawParameterValue (id)->load(); };
    const auto isDefault = [&p] (const char* id) {
        auto* q = p.getState().getParameter (id);
        return std::abs (q->getValue() - q->getDefaultValue()) < 1.0e-6f;
    };
    std::printf ("  a new sound: shape default %d, layer 2 pan default %d, prism off %d; A / B %.0f %%; macro 3 '%s', the cutoff held by %d; preset '%s'\n",
                 isDefault ("shape"), isDefault ("layer2Pan"), raw ("layer3PrismOn") < 0.5f, raw ("mixB"), p.macroName (2).toRawUTF8(),
                 p.macroHolding ("filterCutoff"), p.presetNameNow().toRawUTF8());
    CHECK (isDefault ("shape") && isDefault ("layer2Pan") && raw ("layer3PrismOn") < 0.5f);
    CHECK (std::abs (raw ("mixB") - 40.0f) < 0.01f && raw ("keyRoot") == keyBefore && p.hasSample (GssAudioProcessor::slotA));
    CHECK (p.macroName (2) != "Mine" && p.macroHolding ("filterCutoff") < 0 && p.presetNameNow().isEmpty());
    // The built-in macros "Layers in and out": macro 1 the top down, macro 2 the bottom up.
    p.applyLayerMacros();
    setParameter (p, "macro1", 50.0f);
    const float highOff = p.valueHeard ("layersHighOff");
    std::printf ("  Layers in and out: macro 1 '%s' holds High layers off (%d), at 50 %%: %.0f %%; macro 2 '%s' holds Low layers off (%d)\n",
                 p.macroName (0).toRawUTF8(), p.macroHolding ("layersHighOff"), highOff, p.macroName (1).toRawUTF8(), p.macroHolding ("layersLowOff"));
    CHECK (p.macroHolding ("layersHighOff") == 0 && p.macroHolding ("layersLowOff") == 1 && std::abs (highOff - 50.0f) < 0.5f);
}

// (2026-11-23) The chord input: notes on its channel sound no note and are the chord (with the
// note played; the view's, the room's); let go, the key's triad again; its channel Off, they are
// notes as before.
void testChordInput()
{
    const double rate = 48000.0;
    juce::AudioBuffer<float> audio (2, static_cast<int> (3.0 * rate));
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        double v = 0.0;
        for (int h = 1; h <= 6; ++h)
            v += 0.2 / h * std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * h * i / rate);
        audio.setSample (0, i, static_cast<float> (v));
        audio.setSample (1, i, static_cast<float> (v));
    }
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (audio, rate, "tone");
    CHECK (waitForBuilds (p, 1));
    setParameter (p, "chordChannel", 2.0f);
    CHECK (p.getState().getParameter ("chordChannel")->getCurrentValueAsText() == "Ch 2");
    const auto peakOf = [] (const std::vector<float>& x) {
        float peak = 0.0f;
        for (const float v : x)
            peak = std::max (peak, std::abs (v));
        return peak;
    };
    const auto onCh = [] (int channel, int note) { return juce::MidiMessage::noteOn (channel, note, 0.8f); };
    const auto offCh = [] (int channel, int note) { return juce::MidiMessage::noteOff (channel, note); };
    const auto chordShown = [&p] {
        const auto m = p.getNoteMotions();
        std::uint16_t pcs = 0;
        if (m.count > 0)
            for (const auto pc : m.note[static_cast<std::size_t> (m.count - 1)].chord)
                if (pc >= 0)
                    pcs = static_cast<std::uint16_t> (pcs | (1u << pc));
        return pcs;
    };
    Player play { p, {}, {} };
    // The chord alone: nothing sounds.
    play.run (20, { { 0, onCh (2, 60) }, { 0, onCh (2, 64) }, { 0, onCh (2, 67) } });
    const float quiet = peakOf (play.left);
    // A note on channel 1 with it: the chord C E G and the note's A.
    play.run (40, { { 0, on (57) } });
    const auto held = chordShown();
    // The chord let go: the key's triad on A (no G in it).
    play.run (20, { { 0, offCh (2, 60) }, { 0, offCh (2, 64) }, { 0, offCh (2, 67) } });
    play.run (20);
    const auto after = chordShown();
    play.run (40, { { 0, off (57) } });
    std::printf ("  chord input on channel 2: the chord alone peaks %.4f; with A played the chord %03x (C E G A: 291); let go %03x\n", quiet, held, after);
    CHECK (quiet < 1.0e-4f);
    CHECK (held == ((1u << 0) | (1u << 4) | (1u << 7) | (1u << 9)));
    CHECK (after != 0 && (after & (1u << 7)) == 0 && (after & (1u << 9)) != 0);
    // Off: channel 2's notes are notes.
    setParameter (p, "chordChannel", 0.0f);
    {
        Player again { p, {}, {} };
        again.run (40, { { 0, onCh (2, 57) } });
        const float loud = peakOf (again.left);
        again.run (40, { { 0, offCh (2, 57) } });
        std::printf ("  chord input off: a note on channel 2 peaks %.3f\n", loud);
        CHECK (loud > 0.01f);
    }
}

// (2026-11-23, the user: each track on its own hits) A on a steady tone (one hit, at 0), B a loop
// of clicks: with Position on hits B starts at its own hit's beginning (the click at once), not
// where A's start puts it (in the middle of a hit, dying away).
void testOwnHitsEachTrack()
{
    const double rate = 48000.0;
    juce::AudioBuffer<float> tone (2, static_cast<int> (2.0 * rate)), clicks (2, static_cast<int> (2.0 * rate));
    clicks.clear();
    std::uint32_t noise = 99u;
    for (int i = 0; i < tone.getNumSamples(); ++i)
    {
        const float v = 0.2f * static_cast<float> (std::sin (2.0 * juce::MathConstants<double>::pi * 110.0 * i / rate));
        tone.setSample (0, i, v);
        tone.setSample (1, i, v);
    }
    for (const double at : { 0.2, 0.7, 1.2, 1.7 })
        for (int i = 0; i < static_cast<int> (0.4 * rate) && static_cast<int> (at * rate) + i < clicks.getNumSamples(); ++i)
        {
            noise = noise * 1664525u + 1013904223u;
            const double t = i / rate;
            const double click = i < static_cast<int> (0.003 * rate) ? 0.7 * (static_cast<double> (noise >> 8) / 8388608.0 - 1.0) : 0.0;
            const float v = static_cast<float> (click + 0.5 * std::exp (-t / 0.06) * std::sin (2.0 * juce::MathConstants<double>::pi * 55.0 * t));
            clicks.setSample (0, static_cast<int> (at * rate) + i, v);
            clicks.setSample (1, static_cast<int> (at * rate) + i, v);
        }
    GssAudioProcessor p;
    p.setNonRealtime (true);  // (2026-11-28: as an export renders, not as late as a busy machine makes it)
    prepare (p, rate);
    p.loadSampleForTests (tone, rate, "tone");
    CHECK (waitForBuilds (p, 1));
    p.loadSampleForTests (clicks, rate, "clicks", GssAudioProcessor::slotB);
    CHECK (waitForBuilds (p, 2));
    setParameter (p, "mixB", 100.0f);
    setParameter (p, "speed", 1.0f);
    setParameter (p, "position", 47.0f);  // (0.94 s: 0.24 s into B's hit at 0.7)
    const auto firstPeak = [&] (bool onHits) {
        setParameter (p, "positionHits", onHits ? 1.0f : 0.0f);
        Player play { p, {}, {} };
        play.run (4);
        const std::size_t from = play.left.size();
        play.run (static_cast<int> (0.25 * rate) / block, { { 0, on (57) } });
        float peak = 0.0f;
        for (std::size_t i = from; i < play.left.size(); ++i)
            peak = std::max (peak, std::abs (play.left[i]));
        play.run (40, { { 0, off (57) } });
        return peak;
    };
    const float off = firstPeak (false), onHits = firstPeak (true);
    std::printf ("  each track on its own hits: B's first quarter second peaks %.3f off, %.3f on the hits\n", off, onHits);
    CHECK (onHits > 3.0f * off);
}

// (2026-11-23) The whole presets by where they come from (the factory's, an artist's, the user's),
// by kind and style (drop-downs), each with its notes: shown, edited, saved with it.
void testPresetLibrary()
{
    using Tab = gsseditor::PresetPanel::Tab;
    using Zone = gsseditor::PresetSlot::Zone;
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_plugin_tests_preset_library");
    folder.deleteRecursively();
    folder.createDirectory();
    struct Back
    {
        juce::File folder;
        ~Back()
        {
            GssAudioProcessor::setPresetFolderForTests ({});
            gss::settings::file().deleteFile();
            folder.deleteRecursively();
        }
    } back { folder };
    GssAudioProcessor::setPresetFolderForTests (folder);
    CHECK (GssAudioProcessor::factoryPresetFolder() == folder.getChildFile ("Factory (built in)")
           && GssAudioProcessor::artistsPresetFolder() == folder.getChildFile ("Whole").getChildFile ("Artists"));
    GssAudioProcessor p;
    prepare (p, 48000.0);
    p.setEditorMode (0);
    juce::String error;
    const auto keep = [&] (const juce::File& where, const char* name, GssAudioProcessor::PresetInfo info) {
        p.setPresetInfo (info);
        CHECK (p.savePreset (where.getChildFile (juce::String (name) + GssAudioProcessor::presetExtension), false, error));
    };
    keep (GssAudioProcessor::factoryPresetFolder(), "Dust", { "Pad", "Ambient", "Hold it long" });
    keep (GssAudioProcessor::factoryPresetFolder(), "Sub", { "Bass", "Electronic", "Low and plain" });
    keep (GssAudioProcessor::artistsPresetFolder().getChildFile ("Ana"), "Mist", { "Pad", "Calm", "Ana's" });
    keep (GssAudioProcessor::defaultPresetFolder(), "Mine", {});
    // In the file and back; none: nothing there (as a preset from before).
    const auto dust = GssAudioProcessor::factoryPresetFolder().getChildFile (juce::String ("Dust") + GssAudioProcessor::presetExtension);
    const auto info = GssAudioProcessor::readPresetInfo (dust);
    CHECK (info.type == "Pad" && info.style == "Ambient" && info.notes == "Hold it long");
    CHECK (GssAudioProcessor::readPresetInfo (GssAudioProcessor::defaultPresetFolder().getChildFile (juce::String ("Mine") + GssAudioProcessor::presetExtension)).notes.isEmpty());
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    const auto settle = [&] {
        for (int i = 0; i < 12; ++i)
            e->refreshNow();
    };
    e->pressPresetLibraryForTests();  // (2026-11-30: the library from its key; the slot's name: the list)
    settle();
    auto* panel = e->presetPanelForTests();
    CHECK (panel != nullptr && e->presetsTabShown() == Tab::whole);
    if (panel == nullptr)
        return;
    // The factory's first (there are some); by kind; an artist's; the user's.
    CHECK (panel->sourceChosen() == "factory" && panel->list.rowsShown() == 2 && panel->list.rowOf ("Dust") >= 0);
    panel->chooseFilters ("Bass", {});
    CHECK (panel->list.rowsShown() == 1 && panel->list.rowOf ("Sub") >= 0);
    panel->chooseFilters ({}, "Calm");
    CHECK (panel->list.rowsShown() == 0);
    panel->chooseFilters ({}, {});
    panel->chooseSource ("artist:Ana");
    CHECK (panel->sourceChosen() == "artist:Ana" && panel->list.rowsShown() == 1 && panel->list.rowOf ("Mist") >= 0);
    panel->chooseSource ("yours");
    CHECK (panel->list.rowsShown() == 1 && panel->list.rowOf ("Mine") >= 0);
    // A factory preset loaded: its notes shown; edited there: this sound's; saved: the copy's.
    panel->chooseSource ("factory");
    panel->list.load (panel->list.rowOf ("Dust"), false);
    settle();
    CHECK (p.presetNameNow() == "Dust" && p.presetInfoNow().notes == "Hold it long" && panel->notesShown() == "Hold it long" && panel->kindShown() == "Pad");
    panel->typeNotes ("Hold it longer");
    panel->chooseInfo ("Lead", "Pop");
    CHECK (p.presetInfoNow().notes == "Hold it longer" && p.presetInfoNow().type == "Lead" && p.presetInfoNow().style == "Pop");
    panel->setWithSamples (false);  // (no sample here)
    panel->setName ("Dust copy");
    panel->saveNow();
    settle();
    const auto copy = GssAudioProcessor::defaultPresetFolder().getChildFile (juce::String ("Dust copy") + GssAudioProcessor::presetExtension);
    const auto copied = GssAudioProcessor::readPresetInfo (copy);
    CHECK (copy.existsAsFile() && copied.notes == "Hold it longer" && copied.type == "Lead" && panel->sourceChosen() == "yours" && panel->list.rowsShown() == 2);
    CHECK (GssAudioProcessor::readPresetInfo (dust).notes == "Hold it long");  // (the factory's not touched)
    // The project keeps them.
    {
        juce::MemoryBlock state;
        p.getStateInformation (state);
        GssAudioProcessor q;
        q.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
        CHECK (q.presetInfoNow().notes == "Hold it longer" && q.presetInfoNow().style == "Pop");
    }
    // A kind the lists lack (a file made elsewhere): shown, and kept when the notes are edited.
    {
        p.setPresetInfo ({ "Hyperpop", "Glitch", "Odd" });
        const auto odd = GssAudioProcessor::factoryPresetFolder().getChildFile (juce::String ("Odd") + GssAudioProcessor::presetExtension);
        CHECK (p.savePreset (odd, false, error));
        CHECK (p.loadPreset (odd, error));
        settle();  // (the panel, open, follows the sound: its name changed)
        panel->typeNotes ("Odd, edited");
        CHECK (panel->kindShown() == "Hyperpop" && p.presetInfoNow().type == "Hyperpop" && p.presetInfoNow().style == "Glitch" && p.presetInfoNow().notes == "Odd, edited");
        CHECK (p.loadPreset (copy, error));
        settle();
    }
    // Closed: the slot's tip is the notes; its arrows step through what the panel lists.
    e->pressPresetLibraryForTests();
    settle();
    juce::Component* slotComponent = nullptr;
    const std::function<void (juce::Component&)> walk = [&] (juce::Component& c) {
        for (auto* child : c.getChildren())
        {
            if (slotComponent == nullptr && child->getComponentID() == "presetSlot")
                slotComponent = child;
            walk (*child);
        }
    };
    walk (*editor);
    auto* slot = dynamic_cast<juce::SettableTooltipClient*> (slotComponent);
    CHECK (slot != nullptr && slot->getTooltip().contains ("Hold it longer"));
    e->pressPresetSlotForTests (Zone::after);
    settle();
    const auto stepped = p.presetNameNow();
    CHECK (stepped == "Dust copy" || stepped == "Mine");
    // (2026-11-30) The slot's name: the list under it, the library gone; the artists' one; it pressed: loaded, the list gone.
    e->showPresetsForTests (-1);
    if (auto* open = e->presetDropForTests(); open != nullptr && open->isVisible())
        e->pressPresetSlotForTests (Zone::name);  // (still open from the name pressed above: closed first)
    e->pressPresetSlotForTests (Zone::name);
    settle();
    auto* drop = e->presetDropForTests();
    CHECK (drop != nullptr && drop->isVisible() && e->presetsTabShown() == -1);
    if (drop != nullptr)
    {
        if (auto* artists = dynamic_cast<juce::Button*> (drop->findChildWithID ("presetDropArtists")))
            artists->triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        CHECK (drop->sourceShown() == 1 && drop->list.rowsShown() == 1 && drop->list.rowOf ("Mist") >= 0);
        drop->list.load (drop->list.rowOf ("Mist"), true);
        settle();
        CHECK (p.presetNameNow() == "Mist" && ! drop->isVisible());
    }
    std::printf ("  the library: factory 2, by kind 1, an artist's 1, the user's 1; notes shown, edited, saved with the copy, kept with the project; the arrows: %s\n",
                 stepped.toRawUTF8());
}

void testPresetPanel()
{
    using Part = GssAudioProcessor::Part;
    using Tab = gsseditor::PresetPanel::Tab;
    using Zone = gsseditor::PresetSlot::Zone;
    const double rate = 48000.0;
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_plugin_tests_preset_panel");
    folder.deleteRecursively();
    folder.createDirectory();
    struct Back
    {
        juce::File folder;
        ~Back()
        {
            GssAudioProcessor::setPresetFolderForTests ({});
            gss::settings::file().deleteFile();
            folder.deleteRecursively();
        }
    } back { folder };
    GssAudioProcessor::setPresetFolderForTests (folder);
    CHECK (GssAudioProcessor::presetRoot() == folder && GssAudioProcessor::defaultPresetFolder() == folder.getChildFile ("Whole")
           && GssAudioProcessor::partFolder (Part::space) == folder.getChildFile ("Space"));
    GssAudioProcessor p;
    prepare (p, rate);
    p.setEditorMode (0);
    p.setEditorFolds (0x7f & ~3);
    CHECK (p.presetNameNow().isEmpty() && ! p.presetEdited());
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    const auto settle = [&] {
        for (int i = 0; i < 12; ++i)
            e->refreshNow();
    };
    const auto find = [&] (const juce::String& id) -> juce::Component* {
        juce::Component* found = nullptr;
        const std::function<void (juce::Component&)> walk = [&] (juce::Component& c) {
            for (auto* child : c.getChildren())
            {
                if (found == nullptr && child->getComponentID() == id)
                    found = child;
                walk (*child);
            }
        };
        walk (*editor);
        return found;
    };
    const auto shown = [&] (juce::Component* c) {
        if (c == nullptr)
            return false;
        for (; c != nullptr && c != editor.get(); c = c->getParentComponent())
            if (! c->isVisible())
                return false;
        return true;
    };
    const auto press = [&] (juce::Component* c) {
        // (2026-11-28: its click done here and now; triggerClick's message was not delivered within
        // the 20 ms on the Mac runner, so every press there came to nothing)
        if (auto* b = dynamic_cast<juce::Button*> (c))
        {
            if (b->getClickingTogglesState())
                b->setToggleState (b->getRadioGroupId() != 0 || ! b->getToggleState(), juce::sendNotification);  // (one of a group: on, as a click leaves it)
            if (b->onClick)
                b->onClick();
            else
                b->triggerClick();
        }
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        settle();
    };
    const auto raw = [&] (const char* id) { return p.getState().getRawParameterValue (id)->load(); };
    const auto turn = [&] (const char* id, float value) {
        auto* parameter = p.getState().getParameter (id);
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
        parameter->endChangeGesture();
    };
    const auto near = [] (float a, float b) { return std::abs (a - b) < 0.02f; };
    settle();
    // The slot in the top bar; the panel closed; its name pressed: the panel, at Whole, empty.
    CHECK (shown (find ("presetSlot")) && e->presetSlotSaid().isEmpty() && e->presetsTabShown() == -1 && ! shown (find ("presetPanel")));
    e->pressPresetLibraryForTests();  // (2026-11-30: the library from its key; the slot's name: the list)
    settle();
    auto* panel = e->presetPanelForTests();
    CHECK (panel != nullptr && e->presetsTabShown() == Tab::whole && shown (find ("presetPanel")));
    if (panel == nullptr)
        return;
    CHECK (panel->list.rowsShown() == 0 && panel->saveKeySaid() == "Save" && find ("presetPanel")->getY() > find ("presetSlot")->getBottom()
           && find ("presetPanel")->getBottom() <= editor->getHeight());
    // No name: said so. Kept under a name: its file; this sound is that preset.
    panel->saveNow();
    CHECK (panel->messageShown().containsIgnoreCase ("name") && GssAudioProcessor::defaultPresetFolder().getNumberOfChildFiles (juce::File::findFiles) == 0);
    setParameter (p, "macro2", 30.0f);
    panel->setName ("First pad");
    panel->setWithSamples (false);
    panel->saveNow();
    settle();
    const auto first = GssAudioProcessor::defaultPresetFolder().getChildFile (juce::String ("First pad") + GssAudioProcessor::presetExtension);
    CHECK (first.existsAsFile() && ! GssAudioProcessor::presetCarriesSamples (first) && p.presetNameNow() == "First pad" && ! p.presetEdited());
    CHECK (panel->list.rowsShown() == 1 && panel->list.rowOf ("First pad") >= 0 && panel->messageShown() == "Saved as First pad" && panel->saveKeySaid() == "Replace");
    // A control moved without a hand on it (automation played): not changed. Turned by hand: changed, and the slot marks it.
    setParameter (p, "macro1", 30.0f);
    settle();
    CHECK (! p.presetEdited());
    e->pressPresetLibraryForTests();  // (2026-11-30: the library from its key; the slot's name: the list)
    settle();
    CHECK (e->presetsTabShown() == -1 && e->presetSlotSaid() == "First pad");
    turn ("macro2", 90.0f);
    settle();
    CHECK (p.presetEdited() && e->presetSlotSaid() == "* First pad");
    // Its name there already: asked once more, then replaced.
    e->pressPresetLibraryForTests();  // (2026-11-30: the library from its key; the slot's name: the list)
    settle();
    CHECK (e->presetsTabShown() == Tab::whole);
    const auto before = first.getLastModificationTime();
    panel->saveNow();
    CHECK (panel->saveKeySaid().contains ("First pad") && p.presetEdited() && first.getLastModificationTime() == before);
    panel->saveNow();
    settle();
    CHECK (! p.presetEdited() && panel->messageShown() == "Saved as First pad" && panel->saveKeySaid() == "Replace");
    // ... a name that is written as one there already (what a file's name cannot hold left out): asked too.
    {
        const auto bytes = [] (const juce::File& file) {
            juce::MemoryBlock all;
            file.loadFileAsData (all);
            return all;
        };
        const auto size = first.getSize();
        const auto written = bytes (first);
        turn ("macro4", 77.0f);
        panel->setName ("First: pad?");
        CHECK (panel->saveKeySaid() == "Replace");
        panel->saveNow();
        CHECK (panel->saveKeySaid().contains ("First pad") && bytes (first) == written && GssAudioProcessor::defaultPresetFolder().getNumberOfChildFiles (juce::File::findFiles) == 1);
        panel->saveNow();
        settle();
        CHECK (bytes (first) != written && first.getSize() > size / 2 && GssAudioProcessor::defaultPresetFolder().getNumberOfChildFiles (juce::File::findFiles) == 1 && p.presetNameNow() == "First pad");
        turn ("macro4", 0.0f);
        panel->saveNow();
        panel->saveNow();
        settle();
        // (one of the system's own names, and nothing but what cannot be written: no file)
        panel->setName ("NUL");
        panel->saveNow();
        CHECK (panel->messageShown().contains ("cannot") && GssAudioProcessor::defaultPresetFolder().getNumberOfChildFiles (juce::File::findFiles) == 1);
        panel->setName ("?? :");
        panel->saveNow();
        CHECK (panel->messageShown().contains ("cannot") && GssAudioProcessor::defaultPresetFolder().getNumberOfChildFiles (juce::File::findFiles) == 1 && p.presetNameNow() == "First pad");
    }
    // With its samples and none loaded: said, nothing written.
    panel->setName ("With samples");
    panel->setWithSamples (true);
    panel->saveNow();
    CHECK (panel->messageShown().containsIgnoreCase ("no sample") && ! GssAudioProcessor::defaultPresetFolder().getChildFile (juce::String ("With samples") + GssAudioProcessor::presetExtension).existsAsFile()
           && p.presetNameNow() == "First pad");
    // Another; the first one's row: loaded, the panel still there; pressed twice: the panel gone.
    turn ("macro2", 10.0f);
    panel->setName ("Second: pad?");   // (what a file's name cannot have: left out)
    panel->setWithSamples (false);
    panel->saveNow();
    settle();
    CHECK (GssAudioProcessor::defaultPresetFolder().getChildFile (juce::String ("Second pad") + GssAudioProcessor::presetExtension).existsAsFile() && p.presetNameNow() == "Second pad" && panel->list.rowsShown() == 2);
    panel->list.load (panel->list.rowOf ("First pad"), false);
    settle();
    std::printf ("  presets: First pad loaded from its row: macro 2 at %.1f, this sound is '%s', changed %d, the panel says '%s'\n", raw ("macro2"), p.presetNameNow().toRawUTF8(),
                 static_cast<int> (p.presetEdited()), panel->messageShown().toRawUTF8());
    CHECK (near (raw ("macro2"), 90.0f) && p.presetNameNow() == "First pad" && ! p.presetEdited() && e->presetsTabShown() == Tab::whole && panel->messageShown() == "Loaded First pad");
    panel->list.load (panel->list.rowOf ("Second pad"), true);
    settle();
    CHECK (near (raw ("macro2"), 10.0f) && e->presetsTabShown() == -1 && e->presetSlotSaid().contains ("Second pad"));
    // The mouse itself on a row: pressed, loaded; pressed again at once (twice): the panel gone, and
    // nothing loaded a second time. A press elsewhere while a deletion is asked: only "no".
    {
        e->showPresetsForTests (Tab::whole);
        settle();
        auto& list = panel->list;
        const auto click = [&] (const juce::String& name, int clicks, juce::Point<int> offset = {}) {
            const auto at = (list.rowBox (list.rowOf (name)).getCentre() + offset).toFloat();
            const auto now = juce::Time::getCurrentTime();
            const auto event = [&] (juce::ModifierKeys mods) {
                return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &list, &list, now, at, now, clicks, false);
            };
            list.mouseDown (event (juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier)));
            list.mouseUp (event (juce::ModifierKeys()));
            settle();
        };
        click ("First pad", 1);
        CHECK (p.presetNameNow() == "First pad" && near (raw ("macro2"), 90.0f) && e->presetsTabShown() == Tab::whole);
        turn ("macro2", 55.0f);
        click ("First pad", 2);
        CHECK (e->presetsTabShown() == -1 && near (raw ("macro2"), 55.0f) && p.presetEdited());
        e->showPresetsForTests (Tab::whole);
        settle();
        list.askDelete (list.rowOf ("First pad"));
        click ("Second pad", 1);
        CHECK (! list.isAsking() && p.presetNameNow() == "First pad" && first.existsAsFile());
        click ("Second pad", 1);
        CHECK (p.presetNameNow() == "Second pad" && near (raw ("macro2"), 10.0f));
        e->showPresetsForTests (-1);
    }
    // The slot's arrows: the next (round to the first), the one before.
    e->pressPresetSlotForTests (Zone::after);
    CHECK (p.presetNameNow() == "First pad" && near (raw ("macro2"), 90.0f));
    e->pressPresetSlotForTests (Zone::after);
    CHECK (p.presetNameNow() == "Second pad");
    e->pressPresetSlotForTests (Zone::before);
    CHECK (p.presetNameNow() == "First pad");
    // Renamed where it stands (the one in use: this sound's name with it); a name taken: refused. Deleted.
    e->showPresetsForTests (Tab::whole);
    settle();
    panel->list.startRenaming (panel->list.rowOf ("First pad"));
    CHECK (panel->list.isRenaming());
    panel->list.finishRenaming ("Second pad");
    settle();
    CHECK (first.existsAsFile() && panel->messageShown().contains ("already"));
    panel->list.startRenaming (panel->list.rowOf ("First pad"));
    panel->list.finishRenaming ("Warm pad");
    settle();
    CHECK (! first.existsAsFile() && GssAudioProcessor::defaultPresetFolder().getChildFile (juce::String ("Warm pad") + GssAudioProcessor::presetExtension).existsAsFile() && p.presetNameNow() == "Warm pad"
           && panel->list.rowOf ("Warm pad") >= 0 && panel->list.rowOf ("First pad") < 0);
    panel->list.askDelete (panel->list.rowOf ("Second pad"));
    CHECK (panel->list.isAsking());
    panel->list.answerDelete (false);
    CHECK (GssAudioProcessor::defaultPresetFolder().getChildFile (juce::String ("Second pad") + GssAudioProcessor::presetExtension).existsAsFile());
    panel->list.askDelete (panel->list.rowOf ("Second pad"));
    panel->list.answerDelete (true);
    settle();
    CHECK (! GssAudioProcessor::defaultPresetFolder().getChildFile (juce::String ("Second pad") + GssAudioProcessor::presetExtension).existsAsFile() && panel->list.rowsShown() == 1 && panel->messageShown().contains ("bin"));
    // A file that is no preset: stepped to, said in the slot (the panel closed), nothing loaded.
    GssAudioProcessor::defaultPresetFolder().getChildFile (juce::String ("Zz broken") + GssAudioProcessor::presetExtension).replaceWithText ("not one");
    e->showPresetsForTests (-1);
    e->pressPresetSlotForTests (Zone::after);
    settle();
    CHECK (p.presetNameNow() == "Warm pad" && e->presetSlotSaid().contains ("not a preset"));
    GssAudioProcessor::defaultPresetFolder().getChildFile (juce::String ("Zz broken") + GssAudioProcessor::presetExtension).deleteFile();
    // SPACE's tab: the built-in scenes, one loaded (SPACE's alone: a part of the sound another's); this one kept.
    e->showPresetsForTests (Tab::whole);
    press (find ("presetTabSpace"));
    CHECK (e->presetsTabShown() == Tab::space && panel->list.rowsShown() == gss::numSpaceScenes);
    const juce::String scene = gss::spaceScene (1, gss::InstrumentSettings::maxLayers).name;
    const float macroWas = raw ("macro2");
    CHECK (! p.presetEdited());
    panel->list.load (panel->list.rowOf (scene), false);
    settle();
    CHECK (p.partPicked (Part::space) == scene && near (raw ("macro2"), macroWas) && p.presetEdited() && panel->messageShown() == "Loaded " + scene);
    panel->setName ("My room");
    panel->saveNow();
    settle();
    CHECK (folder.getChildFile ("Space").getChildFile (juce::String ("My room") + GssAudioProcessor::partExtension (Part::space)).existsAsFile() && p.partPicked (Part::space) == "My room"
           && panel->list.rowsShown() == gss::numSpaceScenes + 1 && p.presetNameNow() == "Warm pad");
    // FX's: its sounds. The macros': Starter; MOD's key opens it there. A page's tab: the panel gone.
    press (find ("presetTabFX"));
    CHECK (e->presetsTabShown() == Tab::fx && panel->list.rowsShown() >= 4);
    e->showPresetsForTests (-1);
    e->showPage (2);
    settle();
    press (find ("macroPresets"));
    CHECK (e->presetsTabShown() == Tab::macros && panel->list.rowsShown() == 2 && panel->list.rowOf ("Starter") == 1
           && panel->list.rowOf ("Layers in and out") == 2);  // (2026-11-25: and the layers' macros)
    panel->list.load (panel->list.rowOf ("Starter"), false);
    settle();
    CHECK (p.partPicked (Part::macros) == "Starter" && p.macroHolding ("shape") == 1);
    e->showPage (0);
    settle();
    CHECK (e->presetsTabShown() == -1 && ! shown (find ("presetPanel")));
    // A whole preset with its samples: its file says so, from its head; one cut short does not.
    {
        GssAudioProcessor c;   // (another: this one's sound stays the preset it is)
        prepare (c, rate);
        c.loadSampleForTests (testSample (rate), rate, "partials");
        CHECK (waitForBuilds (c, 1));
        const auto carrying = GssAudioProcessor::defaultPresetFolder().getChildFile (juce::String ("Carrying") + GssAudioProcessor::presetExtension);
        juce::String error;
        bool kept = false;
        for (int i = 0; i < 200 && ! kept; ++i)  // (its sample is packed on a worker: a moment)
        {
            kept = c.savePreset (carrying, true, error);
            if (! kept)
                juce::Thread::sleep (25);
        }
        CHECK (kept && GssAudioProcessor::presetCarriesSamples (carrying));
        juce::MemoryBlock all;
        carrying.loadFileAsData (all);
        const auto cut = GssAudioProcessor::defaultPresetFolder().getChildFile (juce::String ("Cut short") + GssAudioProcessor::presetExtension);
        cut.replaceWithData (all.getData(), 10);
        CHECK (! GssAudioProcessor::presetCarriesSamples (cut) && ! GssAudioProcessor::presetCarriesSamples (folder.getChildFile ("none there")));
        carrying.deleteFile();
        cut.deleteFile();
    }
    // Kept with the project: the name, and that it has been changed.
    CHECK (p.presetEdited());
    juce::MemoryBlock project;
    p.getStateInformation (project);
    {
        GssAudioProcessor q;
        prepare (q, rate);
        q.setStateInformation (project.getData(), static_cast<int> (project.getSize()));
        CHECK (q.presetNameNow() == "Warm pad" && q.presetEdited());
        juce::String error;
        CHECK (q.loadPreset (GssAudioProcessor::defaultPresetFolder().getChildFile (juce::String ("Warm pad") + GssAudioProcessor::presetExtension), error) && ! q.presetEdited());
        juce::MemoryBlock clean;
        q.getStateInformation (clean);
        GssAudioProcessor r;
        prepare (r, rate);
        r.setStateInformation (clean.getData(), static_cast<int> (clean.getSize()));
        CHECK (r.presetNameNow() == "Warm pad" && ! r.presetEdited());
    }
    // The simple mode: the same slot, the same panel; a picker's name there too.
    e->setMode (true);
    settle();
    panel = e->presetPanelForTests();
    CHECK (shown (find ("presetSlot")) && e->presetSlotSaid().contains ("Warm pad") && panel != nullptr);
    e->showPresetsForTests (Tab::space);
    settle();
    CHECK (panel != nullptr && e->presetsTabShown() == Tab::space && panel->list.rowsShown() == gss::numSpaceScenes + 1 && find ("presetPanel")->getBottom() <= editor->getHeight());
    if (panel != nullptr)
        panel->list.load (panel->list.rowOf ("My room"), true);
    settle();
    CHECK (e->presetsTabShown() == -1);
    if (auto* picked = dynamic_cast<juce::Label*> (find ("pickedSpace")))
        CHECK (picked->getText() == "My room");
    else
        CHECK (false);
    editor.reset();
}

// Test logs (2026-11-13, ARCHITECTURE 13.16): a run started and stopped writes its folder (the
// info, the parameters' state and table, a line per block, a line per event, the summary); the
// blocks' lines are as many as the blocks processed, each its length, the samples counted on;
// the note, its end, the two parameters set and the restart the second one makes are in them
// by name; the sound is the same sample for sample with a run going and without; a second start
// is refused; a run still going when the plug-in goes is finished; a file named record... in
// the base folder starts a run, its text in the summary, and its going ends it.
// After the review: the file starts nothing while no audio runs (a host looking the plug-in
// over), and does once blocks come; a run ends by itself at its longest and the file still
// there starts no other until it has gone and come back; another sample rate ends the run and
// the next blocks start one at the new rate; a run whose first block is bypassed counts from
// there all the same (nothing of before it, no instrument said to be new).
void testTestLog()
{
    const double rate = 48000.0;
    const juce::File base = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_test_logs_for_tests");
    base.deleteRecursively();
    GssAudioProcessor::setTestLogFolderForTests (base);
    const int second = static_cast<int> (rate) / block, blocks = 3 * (second / 2);
    juce::File run;
    std::vector<float> outs[2];
    for (int k = 0; k < 2; ++k)
    {
        GssAudioProcessor p;
        p.setNonRealtime (true);  // (waits: the same samples each time)
        prepare (p, rate);
        setParameter (p, "keyRoot", 9.0f);
        p.loadSampleForTests (testSample (rate), rate, "test tones");
        CHECK (waitForBuilds (p, 1));
        CHECK (! p.testLogOn());
        if (k == 1)
        {
            CHECK (p.startTestLog ("a note, snap and position moved"));
            CHECK (p.testLogOn() && ! p.startTestLog());
        }
        Player play { p, {}, {} };
        play.run (second / 2, { { 2, on (69) } });
        setParameter (p, "snap", 30.0f);
        play.run (second / 2);
        setParameter (p, "position", 40.0f);  // (the note starts again there)
        play.run (second / 2, { { 10, off (69) } });
        if (k == 1)
        {
            p.stopTestLog ("done");
            CHECK (! p.testLogOn());
            run = p.testLogFolder();
        }
        outs[k] = play.left;
        outs[k].insert (outs[k].end(), play.right.begin(), play.right.end());
    }
    CHECK (outs[0] == outs[1] && ! outs[0].empty());
    const auto lines = [] (const juce::File& file) {
        juce::StringArray all;
        all.addLines (file.loadFileAsString());
        all.removeEmptyStrings();
        return all;
    };
    const juce::StringArray rows = lines (run.getChildFile ("blocks.csv")), events = lines (run.getChildFile ("events.csv"));
    const juce::String summary = run.getChildFile ("summary.txt").loadFileAsString(), info = run.getChildFile ("info.txt").loadFileAsString();
    CHECK (run.isDirectory() && run.getParentDirectory() == base && base.getNumberOfChildFiles (juce::File::findDirectories) == 1);
    CHECK (rows.size() == blocks + 1);
    juce::StringArray header;
    if (rows.size() > 0)
        header.addTokens (rows[0], ",", {});
    const auto column = [&] (const char* name) { return header.indexOf (name); };
    const int cCount = column ("count"), cSample = column ("sample"), cRestarts = column ("restarts"), cOn = column ("notes_on"), cOff = column ("notes_off"),
              cMs = column ("ms"), cSnap = column ("snap_pct"), cChanges = column ("param_changes"), cVoices = column ("voices");
    CHECK (cCount >= 0 && cSample >= 0 && cRestarts >= 0 && cOn >= 0 && cOff >= 0 && cMs >= 0 && cSnap >= 0 && cChanges >= 0 && cVoices >= 0);
    bool lengths = true, counted = true, timed = true;
    int restarts = 0, notesOn = 0, notesOff = 0, changes = 0, mostVoices = 0;
    double snapLast = -1.0;
    for (int r = 1; r < rows.size() && cCount >= 0 && cSnap >= 0; ++r)
    {
        juce::StringArray cells;
        cells.addTokens (rows[r], ",", {});
        if (cells.size() != header.size())
        {
            lengths = false;
            break;
        }
        lengths = lengths && cells[cCount].getIntValue() == block;
        counted = counted && cells[cSample].getLargeIntValue() == static_cast<juce::int64> (r - 1) * block;
        timed = timed && cells[cMs].getDoubleValue() > 0.0;
        restarts += cells[cRestarts].getIntValue();
        notesOn += cells[cOn].getIntValue();
        notesOff += cells[cOff].getIntValue();
        changes += cells[cChanges].getIntValue();
        mostVoices = std::max (mostVoices, cells[cVoices].getIntValue());
        snapLast = cells[cSnap].getDoubleValue();
    }
    const auto has = [] (const juce::StringArray& all, const char* a, const char* b) {
        for (const juce::String& line : all)
            if (line.contains (a) && line.contains (b))
                return true;
        return false;
    };
    std::printf ("  test log: %d block lines for %d blocks, %d event lines; restarts %d, notes on %d, off %d, parameter changes %d, voices up to %d, "
                 "snap at the end %.1f %%; the sound with a run going %s\n", rows.size() - 1, blocks, events.size() - 1, restarts, notesOn, notesOff,
                 changes, mostVoices, snapLast, outs[0] == outs[1] ? "the same" : "DIFFERENT");
    CHECK (lengths && counted && timed && restarts >= 1 && notesOn == 1 && notesOff == 1 && changes == 2 && mostVoices >= 1 && std::abs (snapLast - 30.0) < 0.01);
    CHECK (has (events, "note_on", ",69,") && has (events, "note_off", ",69,") && has (events, "param", "\"snap\"") && has (events, "param", "\"position\""));
    CHECK (summary.contains (juce::String (blocks)) && summary.contains ("a note, snap and position moved") && summary.contains ("done") && summary.contains ("snap"));
    CHECK (info.contains ("48000") && info.contains ("a note, snap and position moved"));
    CHECK (juce::XmlDocument::parse (run.getChildFile ("state.xml")) != nullptr && lines (run.getChildFile ("parameters.csv")).size() > 100);

    // A run still going when the plug-in goes; the file that starts one and ends it.
    juce::File left, byFile;
    {
        GssAudioProcessor p;
        prepare (p, rate);
        CHECK (p.startTestLog());
        Player play { p, {}, {} };
        play.run (20);
        left = p.testLogFolder();
    }
    CHECK (left != run && left.getChildFile ("summary.txt").existsAsFile() && lines (left.getChildFile ("blocks.csv")).size() == 21);
    {
        GssAudioProcessor p;
        prepare (p, rate);
        Player play { p, {}, {} };
        p.pollTestLog();
        CHECK (! p.testLogOn());
        const juce::File marker = base.getChildFile ("Record this.txt");
        marker.replaceWithText ("from the file");
        play.run (2);
        p.pollTestLog();
        CHECK (p.testLogOn());
        play.run (10);
        p.pollTestLog();
        CHECK (p.testLogOn());
        marker.deleteFile();
        p.pollTestLog();
        CHECK (! p.testLogOn());
        byFile = p.testLogFolder();
        play.run (5);
        p.pollTestLog();
        CHECK (! p.testLogOn());
    }
    CHECK (byFile != left && byFile.getChildFile ("summary.txt").loadFileAsString().contains ("from the file")
           && lines (byFile.getChildFile ("blocks.csv")).size() == 11);
    {
        GssAudioProcessor p;
        prepare (p, rate);
        const juce::File marker = base.getChildFile ("record.txt");
        marker.replaceWithText ("waiting for audio");
        const int runsBefore = base.getNumberOfChildFiles (juce::File::findDirectories);
        p.pollTestLog();
        p.pollTestLog();
        CHECK (! p.testLogOn() && base.getNumberOfChildFiles (juce::File::findDirectories) == runsBefore);
        Player play { p, {}, {} };
        play.run (3);
        p.pollTestLog();
        CHECK (p.testLogOn());
        // Its longest: 0.05 s here.
        GssAudioProcessor::setTestLogLongestSecondsForTests (0.05);
        play.run (12);
        p.pollTestLog();
        CHECK (! p.testLogOn());
        const juce::File limited = p.testLogFolder();
        play.run (3);
        p.pollTestLog();
        CHECK (! p.testLogOn() && limited.getChildFile ("summary.txt").existsAsFile());
        marker.deleteFile();
        play.run (1);
        p.pollTestLog();
        marker.replaceWithText ("again");
        play.run (1);
        p.pollTestLog();
        CHECK (p.testLogOn() && p.testLogFolder() != limited);
        GssAudioProcessor::setTestLogLongestSecondsForTests (0.0);  // (as built again)
        // Another rate.
        const juce::File atOldRate = p.testLogFolder();
        p.setRateAndBufferSizeDetails (44100.0, block);
        p.prepareToPlay (44100.0, block);
        CHECK (! p.testLogOn() && atOldRate.getChildFile ("summary.txt").existsAsFile());
        play.run (2);
        p.pollTestLog();
        CHECK (p.testLogOn() && p.testLogFolder() != atOldRate);
        marker.deleteFile();
        p.pollTestLog();
        CHECK (! p.testLogOn() && p.testLogFolder().getChildFile ("info.txt").loadFileAsString().contains ("44100"));
    }
    {
        // A restart before the run; the run's first block bypassed.
        GssAudioProcessor p;
        p.setNonRealtime (true);
        prepare (p, rate);
        setParameter (p, "keyRoot", 9.0f);
        p.loadSampleForTests (testSample (rate), rate, "test tones");
        CHECK (waitForBuilds (p, 1));
        Player play { p, {}, {} };
        play.run (second / 4, { { 1, on (69) } });
        setParameter (p, "position", 40.0f);
        play.run (second / 4);
        CHECK (p.startTestLog ("begins bypassed"));
        juce::AudioBuffer<float> buffer (2, block);
        juce::MidiBuffer none;
        p.processBlockBypassed (buffer, none);
        play.run (20, { { 2, on (69) } });
        p.stopTestLog();
        const juce::StringArray after = lines (p.testLogFolder().getChildFile ("blocks.csv")), afterEvents = lines (p.testLogFolder().getChildFile ("events.csv"));
        int restartsAfter = 0, bypassedBlocks = 0;
        const int cBypassed = column ("bypassed");
        for (int r = 1; r < after.size() && cRestarts >= 0 && cBypassed >= 0; ++r)
        {
            juce::StringArray cells;
            cells.addTokens (after[r], ",", {});
            restartsAfter += cells[cRestarts].getIntValue();
            bypassedBlocks += cells[cBypassed].getIntValue();
        }
        std::printf ("  test log beginning bypassed, a restart before it: %d block lines, %d bypassed, restarts counted %d, an instrument said new %s\n",
                     after.size() - 1, bypassedBlocks, restartsAfter, has (afterEvents, "built", ",") ? "YES" : "no");
        CHECK (after.size() == 22 && bypassedBlocks == 1 && restartsAfter == 0 && ! has (afterEvents, "built", ",") && has (afterEvents, "note_on", ",69,"));
    }
    GssAudioProcessor::setTestLogFolderForTests ({});
    if (juce::SystemStats::getEnvironmentVariable ("GSS_KEEP_TEST_LOG", {}).isEmpty())  // (set: the files stay, to be looked at)
        base.deleteRecursively();
}

// Two bounces from the same plug-in (prepared again in between, as hosts do) are the same, bit
// for bit, with global sync running free too (the timeline and the seeds start over).
void testBouncesRepeat()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    setParameter (p, "keyRoot", 9.0f);
    setParameter (p, "shape", 0.5f);  // the grains and the tiles
    setParameter (p, "playheadMode", 1.0f);
    setParameter (p, "runFree", 1.0f);
    setParameter (p, "layer2Offset", 0.3f);
    p.loadSampleForTests (testSample (rate), rate, "test tones");
    CHECK (waitForBuilds (p, 1));
    const int second = static_cast<int> (rate) / block;
    std::vector<float> renders[2];
    for (auto& out : renders)
    {
        p.releaseResources();
        prepare (p, rate);
        Player play { p, {}, {} };
        play.run (2 * second, { { 0, on (69) }, { second / 2, on (73) }, { second, off (73) } });
        out = play.left;
    }
    std::printf ("  plug-in: two bounces with global sync running free %s\n", renders[0] == renders[1] ? "identical" : "DIFFER");
    CHECK (renders[0] == renders[1]);
}

void testStateAndRate()
{
    const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_plugin_test.wav");
    {
        const auto audio = testSample (48000.0);
        file.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (new juce::FileOutputStream (file), 48000.0, 2, 24, {}, 0));
        CHECK (writer != nullptr && writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples()));
    }
    juce::MemoryBlock saved;
    {
        GssAudioProcessor p;
        prepare (p, 48000.0);
        setParameter (p, "keyRoot", 9.0f);
        setParameter (p, "shape", 0.7f);
        p.loadSample (file);
        CHECK (waitForBuilds (p, 1));
        p.setEmbedSample (false);  // the path alone (with the sample saved, a missing file would not matter)
        p.setClip (GssAudioProcessor::slotA, { 0.75, 6.0, 0.5, 3.5, false });  // (the tracks: moved, stretched, trimmed)
        p.getStateInformation (saved);
    }
    GssAudioProcessor restored;
    prepare (restored, 48000.0);
    restored.setStateInformation (saved.getData (), static_cast<int> (saved.getSize()));
    CHECK (restored.getSampleFile() == file);
    // (its clip where the project put it, the file reloaded from its path)
    CHECK ((restored.getClip (GssAudioProcessor::slotA) == gss::Clip { 0.75, 6.0, 0.5, 3.5, false }));
    CHECK (std::abs (restored.getState().getParameter ("shape")->convertFrom0to1 (restored.getState().getParameter ("shape")->getValue()) - 0.7f) < 1e-3f);
    CHECK (waitForBuilds (restored, 1));
    Player play { restored, {}, {} };
    play.run (200, { { 0, on (69) } });
    CHECK (play.rmsDb (static_cast<std::size_t> (0.3 * 48000), play.left.size()) > -40.0);

    // Another sample rate: analysed again at it, and the slot for the old rate is not played.
    restored.releaseResources();
    prepare (restored, 44100.0);
    CHECK (waitForBuilds (restored, 2));
    Player again { restored, {}, {} };
    again.run (200, { { 0, on (69) } });
    std::printf ("  plug-in after a change to 44.1 kHz: %s\n", restored.getStatus().text.toRawUTF8());
    CHECK (restored.getStatus().text.contains ("44.1 kHz"));
    CHECK (again.rmsDb (static_cast<std::size_t> (0.3 * 44100), again.left.size()) > -40.0);

    // Back to 48 kHz, then 44.1 and 48 again before the analysis looks: the slot dropped by the
    // flip is built again (the rate it sees is the one it built for).
    restored.releaseResources();
    prepare (restored, 48000.0);
    CHECK (waitForBuilds (restored, 3));
    restored.holdAnalysisForTests (Stop::idle, true);
    CHECK (restored.waitForAnalysisStopForTests (Stop::idle));
    restored.releaseResources();
    prepare (restored, 44100.0);
    restored.releaseResources();
    prepare (restored, 48000.0);
    restored.holdAnalysisForTests (Stop::idle, false);
    CHECK (waitForBuilds (restored, 4));
    CHECK (restored.getStatus().text.contains ("48.0 kHz"));
    Player flipped { restored, {}, {} };
    flipped.run (200, { { 0, on (69) }, { 100, off (69) } });
    CHECK (flipped.rmsDb (static_cast<std::size_t> (0.3 * 48000), static_cast<std::size_t> (0.5 * 48000)) > -40.0);

    // A failed load replaces the sample playing: nothing plays (not the sample before it).
    const auto nowhere = file.getSiblingFile ("gss_plugin_test_nowhere.wav");
    nowhere.deleteFile();
    const int buildsBefore = restored.getStatus().builds;
    restored.loadSample (nowhere);
    CHECK (waitForBuilds (restored, buildsBefore + 1));
    Player gone { restored, {}, {} };
    gone.run (100, { { 0, on (69) } });
    CHECK (restored.getStatus().text.startsWith ("Could not load"));
    CHECK (restored.getStatus().problem.startsWith ("Could not load") && restored.getStatus().problem.contains ("missing"));
    CHECK (gone.rmsDb (static_cast<std::size_t> (0.05 * 48000), gone.left.size()) < -200.0);

    // A missing file: said so, nothing played, its path kept.
    file.deleteFile();
    GssAudioProcessor missing;
    prepare (missing, 48000.0);
    missing.setStateInformation (saved.getData (), static_cast<int> (saved.getSize()));
    CHECK (waitForBuilds (missing, 1));
    CHECK (missing.getStatus().text.contains ("missing") && missing.getSampleFile() == file);
    Player none { missing, {}, {} };
    none.run (100, { { 0, on (69) } });
    CHECK (none.peak() == 0.0f);

    // Not audio: said so, once (no rebuilding over and over).
    file.replaceWithText ("this is not a wave file");
    GssAudioProcessor corrupt;
    prepare (corrupt, 48000.0);
    corrupt.loadSample (file);
    CHECK (waitForBuilds (corrupt, 1));
    std::this_thread::sleep_for (std::chrono::milliseconds (400));
    CHECK (corrupt.getStatus().builds == 1 && corrupt.getStatus().text.startsWith ("Could not load"));
    CHECK (corrupt.getStatus().problem.contains ("not a readable audio file"));
    file.deleteFile();
}

// What went wrong with a load is said in the sample's window (2026-11-10: it was only ever in a
// line nobody saw): a file that could not be loaded, a sample longer than the limit cut to it.
// Each track its own; gone once the track is fine again.
void testLoadProblems()
{
    const double rate = 44100.0;
    const auto slotA = GssAudioProcessor::slotA, slotB = GssAudioProcessor::slotB;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "fine");
    CHECK (waitForBuilds (p, 1));
    CHECK (p.getStatus().ready && p.getStatus().problem.isEmpty() && p.getStatus().problemB.isEmpty());
    // B's file is not there: B's window says so, A's nothing.
    const auto nowhere = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_plugin_test_problem_nowhere.wav");
    nowhere.deleteFile();
    p.loadSample (nowhere, slotB);
    CHECK (waitForBuilds (p, 2));
    CHECK (p.getStatus().problemB.startsWith ("Could not load gss_plugin_test_problem_nowhere.wav") && p.getStatus().problemB.contains ("missing"));
    CHECK (p.getStatus().problem.isEmpty() && p.getStatus().ready);
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
        auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
        CHECK (e != nullptr);
        if (e != nullptr)
        {
            e->refreshNow();
            CHECK (e->sampleViewOf (slotB).problemShown() == p.getStatus().problemB);
            CHECK (e->sampleViewOf (slotA).problemShown().isEmpty());
        }
    }
    // While another is being loaded there, and once it is: nothing wrong any more.
    p.holdAnalysisForTests (Stop::idle, true);
    CHECK (p.waitForAnalysisStopForTests (Stop::idle));
    p.loadSampleForTests (testSample (rate), rate, "fine too", slotB);
    CHECK (p.getStatus().busyB && p.getStatus().problemB.isEmpty());
    p.holdAnalysisForTests (Stop::idle, false);
    CHECK (waitForBuilds (p, 3));
    CHECK (p.getStatus().problemB.isEmpty() && p.getStatus().textB.startsWith ("Ready"));
    p.clearSample (slotB);
    CHECK (waitForBuilds (p, 4));
    // Longer than the limit: the first three minutes play, and it says so (with its own length).
    const double sourceRate = 8000.0;
    juce::AudioBuffer<float> longTake (1, static_cast<int> (190.0 * sourceRate));
    for (int i = 0; i < longTake.getNumSamples(); ++i)
        longTake.setSample (0, i, 0.2f * static_cast<float> (std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * i / sourceRate)));
    p.loadSampleForTests (longTake, sourceRate, "long take");
    CHECK (waitForBuilds (p, 5));
    std::printf ("  a sample over the limit: '%s'\n", p.getStatus().problem.toRawUTF8());
    CHECK (p.getStatus().ready && p.getStatus().text.contains ("180.0 s"));
    CHECK (p.getStatus().problem.contains ("first 3 min") && p.getStatus().problem.contains ("long take") && p.getStatus().problem.contains ("3:10"));
    // Analysed again (another split): the same sample, still cut, still said.
    setParameter (p, "layers", 4.0f);
    CHECK (waitForBuilds (p, 6));
    CHECK (p.getStatus().ready && p.getStatus().problem.contains ("first 3 min"));
    // A short one in its place: nothing to say.
    p.loadSampleForTests (testSample (rate), rate, "short");
    CHECK (waitForBuilds (p, 7));
    CHECK (p.getStatus().ready && p.getStatus().problem.isEmpty());
}

// What a computer whose processor cannot run the engine gets in the plug-in's place (2026-11-10):
// the same buses, no sound, no controls, a window that says why; and the project's state handed
// back to the host byte for byte, so saving there keeps every setting.
void testNotice()
{
    using gss::shell::Reason;
    for (const Reason reason : { Reason::noAvx2, Reason::engineNotLoaded })
    {
        gss::shell::NoticeProcessor p (reason);
        CHECK (p.getReason() == reason);
        CHECK (p.getName() == juce::String (JucePlugin_Name));
        // The name (2026-11-13: Tyndall, by Marlou Audio) and where its files go: a folder of that
        // name for the presets, the analysis cache and the test logs.
        GssAudioProcessor::setTestLogFolderForTests ({});
        CHECK (p.getName() == "Tyndall");
        {
            // The presets of the plug-in under its old name are offered too (those the new folder
            // has none of the same name of), after its own.
            CHECK (GssAudioProcessor::legacyPresetFolder().getParentDirectory().getFileName() == "Granular Spectral Synth"
                   && GssAudioProcessor::legacyPresetFolder().getFileName() == "Presets");
            const juce::File base = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_preset_folders_test");
            base.deleteRecursively();
            const juce::File own = base.getChildFile ("new"), old = base.getChildFile ("old");
            own.createDirectory();
            old.createDirectory();
            for (const char* name : { "b.gsspreset", "a.gsspreset", "notes.txt" })
                own.getChildFile (name).replaceWithText ("x");
            for (const char* name : { "a.gsspreset", "z from before.gsspreset", "c from before.gsspreset" })
                old.getChildFile (name).replaceWithText ("y");
            int fromOld = -1;
            const auto offered = GssAudioProcessor::presetsToOffer (own, old, fromOld);
            juce::String names;
            for (const auto& f : offered)
                names << f.getParentDirectory().getFileName() << "/" << f.getFileNameWithoutExtension() << " ";
            CHECK (names == "new/a new/b old/c from before old/z from before " && fromOld == 2);
            int none = -1;
            CHECK (GssAudioProcessor::presetsToOffer (own, base.getChildFile ("missing"), none).size() == 2 && none == 0);
            base.deleteRecursively();
        }
        CHECK (GssAudioProcessor::presetRoot().getParentDirectory().getFileName() == "Tyndall"
               && GssAudioProcessor::testLogBaseFolder().getParentDirectory().getFileName() == "Tyndall"
               && AnalysisCache::defaultFolder().getFullPathName().contains ("Tyndall")
               && ! AnalysisCache::defaultFolder().getFullPathName().contains ("Granular"));
        CHECK (p.getBusCount (true) == 0 && p.getBusCount (false) == 1 && p.getTotalNumOutputChannels() == 2);
        CHECK (p.acceptsMidi() && ! p.producesMidi() && p.hasEditor() && p.getParameters().isEmpty());
        {
            // the layouts the real plug-in takes, and no others
            GssAudioProcessor real;
            juce::AudioProcessor::BusesLayout stereo, mono;
            stereo.outputBuses.add (juce::AudioChannelSet::stereo());
            mono.outputBuses.add (juce::AudioChannelSet::mono());
            CHECK (p.checkBusesLayoutSupported (stereo) && real.checkBusesLayoutSupported (stereo));
            CHECK (! p.checkBusesLayoutSupported (mono) && ! real.checkBusesLayoutSupported (mono));
        }
        p.setRateAndBufferSizeDetails (48000.0, 256);
        p.prepareToPlay (48000.0, 256);
        juce::AudioBuffer<float> buffer (2, 256);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 256; ++i)
                buffer.setSample (ch, i, 0.5f);  // (a host's buffer is not always cleared)
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
        p.processBlock (buffer, midi);
        CHECK (buffer.getMagnitude (0, 256) == 0.0f);
        // The state: none yet; then the host's, as it came.
        juce::MemoryBlock out;
        p.getStateInformation (out);
        CHECK (out.getSize() == 0);
        const char saved[] = "GSS1 whatever the real plug-in wrote into the project";
        p.setStateInformation (saved, static_cast<int> (sizeof (saved)));
        p.getStateInformation (out);
        CHECK (out.getSize() == sizeof (saved) && std::memcmp (out.getData(), saved, sizeof (saved)) == 0);
        p.getStateInformation (out);  // (asked twice: the same again, not twice the bytes)
        CHECK (out.getSize() == sizeof (saved));
        // What it says.
        const auto text = gss::shell::noticeText (reason);
        CHECK (text.headline.isNotEmpty() && text.detail.isNotEmpty() && text.kept.isNotEmpty());
        CHECK (reason == Reason::noAvx2 ? text.detail.contains ("AVX2") : text.detail.contains (GSS_ENGINE_FILE));
        // Promised: the settings (the bytes above). Not promised: what the host keeps of its own
        // for the track, its automation; the window says that too.
        CHECK (text.kept.contains ("settings") && text.kept.contains ("utomation") && ! text.kept.containsIgnoreCase ("nothing is lost"));
        std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
        CHECK (editor != nullptr && editor->getWidth() >= 480 && editor->getHeight() >= 160 && ! editor->isResizable());
    }
    // The other way round: a project saved by the notice before any state reached it gives the
    // real plug-in nothing, which it takes as nothing to restore.
    {
        GssAudioProcessor real;
        const float before = real.getState().getParameter ("layers")->getValue();
        real.setStateInformation (nullptr, 0);
        CHECK (real.getState().getParameter ("layers")->getValue() == before);
    }
    // The engine's file: not there, or there and refused by Windows (whose error number is shown,
    // to be passed on to whoever is asked for help).
    {
        const auto missing = gss::shell::noticeText (Reason::engineNotLoaded, gss::shell::engineFileMissing);
        const auto refused = gss::shell::noticeText (Reason::engineNotLoaded, 193);
        CHECK (missing.headline != refused.headline && missing.detail != refused.detail);
        CHECK (! missing.detail.contains ("error") && refused.detail.contains ("error 193"));
        CHECK (gss::shell::noticeText (Reason::engineNotLoaded).detail == missing.detail);
        CHECK (gss::shell::noticeText (Reason::noAvx2, 193).detail == gss::shell::noticeText (Reason::noAvx2).detail);
        const gss::shell::NoticeProcessor refusedOne (Reason::engineNotLoaded, 193), oldOne (Reason::noAvx2, 193);
        CHECK (refusedOne.getSystemError() == 193 && oldOne.getSystemError() == 0);
    }
    // The reason the shell's entry leaves for the processor it makes next.
    gss::shell::setNoticeReason (Reason::engineNotLoaded, 5);
    CHECK (gss::shell::noticeReason() == Reason::engineNotLoaded && gss::shell::noticeSystemError() == 5);
    gss::shell::setNoticeReason (Reason::noAvx2);
    CHECK (gss::shell::noticeReason() == Reason::noAvx2 && gss::shell::noticeSystemError() == 0);
}

// By name only: the notice's three windows as pictures, for the eye.
void testNoticeShots()
{
    const auto temp = juce::File::getSpecialLocation (juce::File::tempDirectory);
    struct Shot
    {
        gss::shell::Reason reason;
        unsigned long systemError;
        const char* file;
    };
    for (const Shot& wanted : { Shot { gss::shell::Reason::noAvx2, 0, "gss_ui_notice_processor.png" },
                                Shot { gss::shell::Reason::engineNotLoaded, gss::shell::engineFileMissing, "gss_ui_notice_engine.png" },
                                Shot { gss::shell::Reason::engineNotLoaded, 193, "gss_ui_notice_engine_refused.png" } })
    {
        gss::shell::NoticeProcessor p (wanted.reason, wanted.systemError);
        std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
        const auto shot = editor->createComponentSnapshot (editor->getLocalBounds(), true, 2.0f);
        const auto out = temp.getChildFile (wanted.file);
        out.deleteFile();
        juce::FileOutputStream stream (out);
        juce::PNGImageFormat().writeImageToStream (shot, stream);
        std::printf ("  saved %s\n", out.getFullPathName().toRawUTF8());
    }
}

// The colours in one table (2026-11-13, UI_PLAN decision 16): the dark look's space, paper and
// tungsten are the art direction's, every role has a colour, and what draws reads the theme in
// use each time it draws (a picture under another theme is another picture, and the first one
// again once it is back; the material's grain, a tile made once, is made again for it).
void testTheme()
{
    const gssui::Theme& dark = gssui::Theme::dark();
    CHECK (&gssui::theme() == &dark);  // (until another is asked for)
    CHECK (dark.background == juce::Colour (0xff09090b) && dark.text == juce::Colour (0xffe9e6e1) && dark.accent == juce::Colour (0xffffd8b7));
    CHECK (gssui::Theme::numRoles > 40);
    gssui::Theme other = dark;
    int n = 0;
    for (const auto& role : gssui::Theme::roles())
    {
        CHECK (role.name != nullptr && (dark.*role.colour).isOpaque());
        other.*role.colour = juce::Colour (0xff000000u | (static_cast<juce::uint32> (++n) * 0x030507u & 0xffffffu));  // (each its own)
    }
    CHECK (gssui::Theme::numRoles <= 85);  // (past that the line above would repeat a colour)
    // (the names the code draws with: Ui.h's, and the material's in SpaceWidgets.h)
    using Six = std::array<juce::Colour, 6>;
    const auto named = [] {
        return Six { juce::Colour (gssui::colours::text), juce::Colour (gssui::colours::accent), juce::Colour (gssui::colours::dim),
                     juce::Colour (gssui::mat::paper),    juce::Colour (gssui::mat::tungsten),   juce::Colour (gssui::mat::smoke) };
    };
    CHECK (named() == (Six { dark.text, dark.accent, dark.dim, dark.text, dark.accent, dark.dim }));

    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    const auto picture = [&] {
        juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
        return editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f).convertedToFormat (juce::Image::ARGB);
    };
    const auto different = [] (const juce::Image& a, const juce::Image& b) {
        int count = 0;
        const juce::Image::BitmapData da (a, juce::Image::BitmapData::readOnly), db (b, juce::Image::BitmapData::readOnly);
        for (int y = 0; y < da.height; ++y)
            for (int x = 0; x < da.width; ++x)
                count += da.getPixelColour (x, y) != db.getPixelColour (x, y) ? 1 : 0;
        return count;
    };
    const auto grain = [] {
        juce::Image im (juce::Image::ARGB, 64, 64, true, juce::SoftwareImageType());
        juce::Graphics g (im);
        gssui::mat::grain (g, { 0.0f, 0.0f, 64.0f, 64.0f }, 4.0f, 1.0f);
        return im;
    };
    const juce::Image first = picture(), firstGrain = grain();
    CHECK (different (firstGrain, juce::Image (juce::Image::ARGB, 64, 64, true, juce::SoftwareImageType())) > 1000);  // (it draws something)

    gssui::useTheme (other);
    CHECK (&gssui::theme() == &other);
    CHECK (named() == (Six { other.text, other.accent, other.dim, other.text, other.accent, other.dim }));
    CHECK (gssui::colours::accent.withAlpha (0.5f) == other.accent.withAlpha (0.5f));
    const juce::Image second = picture();
    const int changed = different (first, second);
    std::printf ("  another theme: %d of %d pixels of MAIN differ\n", changed, first.getWidth() * first.getHeight());
    CHECK (changed > first.getWidth() * first.getHeight() / 100);
    CHECK (different (firstGrain, grain()) > 1000);

    gssui::useTheme (dark);
    CHECK (&gssui::theme() == &dark);
    CHECK (different (first, picture()) == 0);
    CHECK (different (firstGrain, grain()) == 0);
}

// By name only (it writes pictures): the five pages as the software look draws them, with no
// window (so no GL, and the pages change at once), into the temp folder's gss_theme_shots/<the
// environment's GSS_SHOT_TAG, else "now">. For a change to the colours that should not show:
// the pictures before and after it are the same.
void testThemeShots()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    setParameter (p, "layer2Distance", 46.0f);
    setParameter (p, "layer3Pan", 30.0f);
    setParameter (p, "fogAmount", 60.0f);
    // (GSS_SHOT_FOLDS: the sections open, as bits; GSS_SHOT_CLASSIC: the layers in Classic)
    if (const auto folds = juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_FOLDS", {}); folds.isNotEmpty())
        p.setEditorFolds (folds.getHexValue32());
    if (juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_CLASSIC", {}).isNotEmpty())
        setParameter (p, "layerMode", 1.0f);
    // (GSS_SHOT_THEME=light: the light look)
    struct BackToDark
    {
        ~BackToDark()
        {
            gss::settings::file().deleteFile();
            gssui::useTheme (gssui::Theme::dark());
        }
    } backToDark;
    if (juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_THEME", {}) == "light")
        gss::settings::set ("theme", "light");
    if (juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_SIMPLE", {}).isNotEmpty())
        gss::settings::set ("mode", "simple");
    // (GSS_SHOT_MACROS: macro 3 named, holding four controls, at 60 %; GSS_SHOT_LINKING: the editor linking it)
    if (juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_MACROS", {}).isNotEmpty())
    {
        p.setMacroName (2, "Brightness");
        p.linkMacro (2, "shape", 0.2f, 0.8f);
        p.linkMacro (2, "filterCutoff", 0.3f, 1.0f);
        p.linkMacro (2, "layer2Volume", 0.9f, 0.4f);
        p.linkMacro (2, "spaceWidth", 0.0f, 1.0f);
        p.linkMacro (4, "attack", 0.0f, 0.6f);
        setParameter (p, "macro3", 60.0f);
    }
    // (GSS_SHOT_ROUTES: so many modulation routes in use)
    for (int k = 1; k <= juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_ROUTES", {}).getIntValue() && k <= 16; ++k)
    {
        setParameter (p, ("mod" + juce::String (k) + "Source").toRawUTF8(), static_cast<float> (1 + k % 8));
        setParameter (p, ("mod" + juce::String (k) + "Target").toRawUTF8(), static_cast<float> (k));
    }
    if (const int n = juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_LAYERS", {}).getIntValue(); n > 0)
    {
        const int before = p.getStatus().builds;
        setParameter (p, "layers", static_cast<float> (n));
        waitForBuilds (p, before + 1);
        for (int i = 0; i < 300 && p.getStatus().busy; ++i)
            waitForBuilds (p, p.getStatus().builds + 1);
    }
    // (GSS_SHOT_ROUTING: a few routes made with the sources' keys, the wheel up, a note held; "arm":
    // LFO 2 being routed; a number: so many more routes of LFO 3's)
    const auto routing = juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_ROUTING", {});
    if (routing.isNotEmpty())
    {
        using Source = gssmod::Source;
        setParameter (p, "macro1", 35.0f);
        setParameter (p, "macro3", 50.0f);
        setParameter (p, "macro5", 20.0f);
        p.setMacroName (2, "Shimmer");
        p.linkMacro (2, "spray", 0.25f, 0.85f);
        p.addRoute (static_cast<int> (Source::lfo1), gssmod::macroTarget1, 0.3f);
        p.addRoute (static_cast<int> (Source::lfo1), gssmod::filterCutoff, -0.25f);
        p.addRoute (static_cast<int> (Source::lfo2), gssmod::position, 0.2f);
        p.addRoute (static_cast<int> (Source::env1), gssmod::macroTarget1 + 4, 0.6f);
        p.addRoute (static_cast<int> (Source::modWheel), gssmod::macroTarget1 + 2, 0.4f);
        p.addRoute (static_cast<int> (Source::velocity), gssmod::density, 0.3f);
        p.addRoute (static_cast<int> (Source::lfo2), gssmod::fxMaster1 + 4, 0.5f);
        p.addRoute (static_cast<int> (Source::modWheel), gssmod::mixB, 0.3f);  // (2026-11-21: the A / B mix's mark, down its travel)
        p.setRouteOn (p.routeFor (static_cast<int> (Source::velocity), gssmod::density), false);
        for (int t = 0; t < routing.getIntValue(); ++t)
            p.addRoute (static_cast<int> (Source::lfo3), gssmod::layerVolume1 + t, 0.2f);
        Player player { p, {}, {} };
        player.run (4, { { 0, juce::MidiMessage::controllerEvent (1, 1, 100) }, { 0, on (60) } });
    }
    // (GSS_SHOT_CHORD: the chord input on channel 2 holding B-flat D F, A played, To chord on, Tune
    // noise at 80 %: HARMONY's dots lit, the tag under Snap; 2026-11-26)
    std::unique_ptr<Player> chordPlayer;
    if (juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_CHORD", {}).isNotEmpty())
    {
        setParameter (p, "chordChannel", 2.0f);
        setParameter (p, "snapToChord", 1.0f);
        setParameter (p, "noiseTune", 80.0f);
        chordPlayer = std::make_unique<Player> (Player { p, {}, {} });
        chordPlayer->run (4, { { 0, juce::MidiMessage::noteOn (2, 58, 0.8f) }, { 0, juce::MidiMessage::noteOn (2, 62, 0.8f) }, { 0, juce::MidiMessage::noteOn (2, 65, 0.8f) },
                               { 1, on (57) } });
    }
    // (GSS_SHOT_STRIPS: a note held as each picture is taken, so the tracks' strips show what sounds
    // (2026-11-21): B loaded too, the layers apart, a third of the grains from B; "tiles": Shape
    // towards the tiles; a number after a colon: Position, per cent)
    const auto stripShots = juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_STRIPS", {});
    std::unique_ptr<Player> stripPlayer;
    if (stripShots.isNotEmpty())
    {
        p.loadSampleForTests (testSample (rate), rate, "partials B", GssAudioProcessor::slotB);
        waitForBuilds (p, 2);
        for (int i = 0; i < 300 && ! p.hasSample (GssAudioProcessor::slotB); ++i)
            waitForBuilds (p, p.getStatus().builds + 1);
        setParameter (p, "mixB", 35.0f);
        setParameter (p, "position", stripShots.contains (":") ? stripShots.fromFirstOccurrenceOf (":", false, false).getFloatValue() : 30.0f);
        setParameter (p, "speed", 0.25f);
        setParameter (p, "spray", 0.12f);
        setParameter (p, "density", 4.0f);
        setParameter (p, "shape", stripShots.startsWith ("tiles") ? 0.6f : 0.15f);
        for (int k = 2; k <= 6; ++k)
            setParameter (p, ("layer" + juce::String (k) + "Offset").toRawUTF8(), -0.22f * static_cast<float> (k - 1));
        stripPlayer = std::make_unique<Player> (Player { p, {}, {} });
        stripPlayer->run (30, { { 0, on (60) } });
    }
    // (GSS_SHOT_PRESETS: the presets' panel, a few presets kept in a folder of its own)
    const bool presetShots = juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_PRESETS", {}).isNotEmpty();
    struct PresetsBack
    {
        juce::File folder;
        ~PresetsBack()
        {
            if (folder != juce::File())
            {
                GssAudioProcessor::setPresetFolderForTests ({});
                folder.deleteRecursively();
            }
        }
    } presetsBack;
    if (presetShots)
    {
        using Part = GssAudioProcessor::Part;
        presetsBack.folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_shot_presets");
        presetsBack.folder.deleteRecursively();
        presetsBack.folder.createDirectory();
        GssAudioProcessor::setPresetFolderForTests (presetsBack.folder);
        juce::String error;
        for (const char* name : { "Broken Radio", "Frost Choir", "Glass Rain", "Night Bus", "Paper Wind", "Slow Tide" })
            p.savePreset (GssAudioProcessor::defaultPresetFolder().getChildFile (juce::String (name) + GssAudioProcessor::presetExtension), false, error);
        for (const char* name : { "Cathedral Dust", "Old Tape" })
            if (! p.savePreset (GssAudioProcessor::defaultPresetFolder().getChildFile (juce::String (name) + GssAudioProcessor::presetExtension), true, error))
                std::printf ("  (a preset with its samples not saved: %s)\n", error.toRawUTF8());
        GssAudioProcessor::legacyPresetFolder().createDirectory();
        p.savePreset (GssAudioProcessor::legacyPresetFolder().getChildFile (juce::String ("Old Pad") + GssAudioProcessor::oldPresetExtension), false, error);
        for (const char* name : { "Left Drift", "Wide Hall" })
            p.savePart (Part::space, GssAudioProcessor::partFolder (Part::space).getChildFile (juce::String (name) + GssAudioProcessor::partExtension (Part::space)), error);
        p.savePart (Part::fx, GssAudioProcessor::partFolder (Part::fx).getChildFile (juce::String ("My Crush") + GssAudioProcessor::partExtension (Part::fx)), error);
        for (const char* name : { "Glitch Set", "Pad Set" })
            p.savePart (Part::macros, GssAudioProcessor::partFolder (Part::macros).getChildFile (juce::String (name) + GssAudioProcessor::partExtension (Part::macros)), error);
        p.loadPreset (GssAudioProcessor::defaultPresetFolder().getChildFile (juce::String ("Cathedral Dust") + GssAudioProcessor::presetExtension), error);
        // (2026-11-23) the factory's: the real one and a few made up; an artist's; the real one loaded
        const auto factory = GssAudioProcessor::factoryPresetFolder();
        struct Made
        {
            const char *name, *type, *style, *notes;
        };
        const Made made[] { { "Dust Choir", "Pad", "Ambient", "A choir or vocal sample. Hold notes long." },
                            { "Night Keys", "Keys", "Lo-fi", "A piano or Rhodes sample." },
                            { "Glass Plucks", "Pluck", "Electronic", "Short notes." },
                            { "Under Ice", "Drone", "Cinematic", "One low note, held." } };
        for (const auto& m : made)
        {
            p.setPresetInfo ({ m.type, m.style, m.notes });
            p.savePreset (factory.getChildFile (juce::String (m.name) + GssAudioProcessor::presetExtension), false, error);
        }
        p.savePreset (GssAudioProcessor::artistsPresetFolder().getChildFile ("Example Artist").getChildFile (juce::String ("Mist") + GssAudioProcessor::presetExtension), false, error);
        const auto real = juce::File::getCurrentWorkingDirectory().getChildFile ("presets/Factory/Color Bass.tynpreset");
        if (real.copyFileTo (factory.getChildFile ("Color Bass.tynpreset")))
            p.loadPreset (factory.getChildFile ("Color Bass.tynpreset"), error);
    }
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    if (routing.startsWith ("arm"))
        e->armForTests (static_cast<int> (gssmod::Source::lfo2));
    // (GSS_SHOT_HOVER=n: the mouse over macro n's cell in the bar: what it holds lit)
    if (const int hovered = juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_HOVER", {}).getIntValue(); hovered > 0)
        e->hoverMacroForTests (hovered - 1);
    if (routing.contains ("ask"))
    {
        e->showPage (2);
        for (int i = 0; i < 14; ++i)
            e->refreshNow();
        e->askControlForTests ("macro3");
    }
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("gss_theme_shots")
                            .getChildFile (juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_TAG", "now"));
    folder.createDirectory();
    const auto save = [&] (const juce::String& name) {
        for (int i = 0; i < 16; ++i)
            e->refreshNow();  // (a page's or a view's fade: through)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        if (stripPlayer != nullptr)
        {
            // (the note still sounding: a few blocks, each seen as a tick sees it)
            for (int i = 0; i < 24; ++i)
            {
                stripPlayer->run (2);
                juce::Thread::sleep (8);
                e->refreshNow();
            }
        }
        const auto shot = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
        const auto out = folder.getChildFile (name + ".png");
        out.deleteFile();
        juce::FileOutputStream stream (out);
        CHECK (juce::PNGImageFormat().writeImageToStream (shot, stream));
        std::printf ("  saved %s\n", out.getFullPathName().toRawUTF8());
    };
    if (juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_LINKING", {}).isNotEmpty())
    {
        e->showPage (2);
        if (auto* key = dynamic_cast<juce::Button*> (editor->findChildWithID ("macroLink3")))
            key->triggerClick();
        e->linkGesture ("", {});
        e->setLinkingForTests (2);
    }
    if (presetShots)
    {
        // The panel at each tab; a name there already asked once more; one of the user's asked whether to delete it.
        e->showPresetsForTests (0);
        save ("presets_closed_first");
        static const char* const tabNames[] { "whole", "space", "fx", "macros" };
        for (int tab = 0; tab < 4; ++tab)
        {
            e->showPresetsForTests (tab);
            save (juce::String ("presets_") + tabNames[tab]);
        }
        e->showPresetsForTests (0);
        if (auto* panel = e->presetPanelForTests())
        {
            for (int i = 0; i < 4; ++i)
                e->refreshNow();
            panel->setName ("Glass Rain");
            panel->saveNow();
            panel->list.askDelete (panel->list.rowOf ("Night Bus"));
            save ("presets_asking");
            panel->list.answerDelete (false);
            panel->setName ("");
            panel->saveNow();
            save ("presets_said");
        }
        e->showPresetsForTests (-1);
        if (auto* parameter = p.getState().getParameter ("macro1"))
        {
            parameter->beginChangeGesture();
            parameter->setValueNotifyingHost (0.4f);
            parameter->endChangeGesture();
        }
        save ("presets_closed");
        // A menu as the look draws it (a box's choices: the first chosen, the third under the mouse).
        if (auto* slot = editor->findChildWithID ("presetSlot"); slot != nullptr || editor->getNumChildComponents() > 0)
        {
            auto& look = (slot != nullptr ? *slot : *editor->getChildComponent (0)).getLookAndFeel();
            const int w = 150, h = 10 + 6 * 26 + 9 + 26;
            juce::Image menu (juce::Image::ARGB, w + 40, h + 40, true);
            {
                juce::Graphics g (menu);
                g.fillAll (gssui::colours::background);
                g.setOrigin (20, 20);
                look.drawPopupMenuBackground (g, w, h);
                const char* const items[] { "C", "C sharp", "D", "E flat", "E", "F" };
                for (int i = 0; i < 6; ++i)
                    look.drawPopupMenuItem (g, { 5, 5 + i * 26, w - 10, 26 }, false, true, i == 2, i == 0, false, items[i], {}, nullptr, nullptr);
                look.drawPopupMenuItem (g, { 5, 5 + 6 * 26, w - 10, 9 }, true, true, false, false, false, {}, {}, nullptr, nullptr);
                look.drawPopupMenuItem (g, { 5, 5 + 6 * 26 + 9, w - 10, 26 }, false, false, false, false, true, "Not now", {}, nullptr, nullptr);
            }
            const auto out = folder.getChildFile ("menu.png");
            out.deleteFile();
            juce::FileOutputStream stream (out);
            CHECK (juce::PNGImageFormat().writeImageToStream (menu, stream));
        }
        return;
    }
    for (int page = 0; page < 5; ++page)
    {
        e->showPage (page);
        save ("page" + juce::String (page));
    }
    // SPACE's and FX's other views (2026-11-14: the column beside the room).
    using Kind = gssui::SpaceSelection::Kind;
    const auto press = [&] (gssui::SpaceControls& controls, const char* name) {
        if (auto* c = controls.controlForTests (name))
        {
            const auto at = c->getLocalBounds().getCentre().toFloat();
            c->mouseUp (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys(), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, c, c,
                                          juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1, false));
        }
    };
    e->showPage (3);
    auto& space = e->spaceControlsForTests (false);
    space.select (Kind::layer, 2);
    save ("space_layer");
    space.select (Kind::attacks);
    save ("space_attacks");
    space.select (Kind::all);
    save ("space_all");
    press (space, "Presets");
    save ("space_presets");
    press (space, "Presets");
    e->showPage (4);
    auto& fx = e->spaceControlsForTests (true);
    fx.select (Kind::all);
    save ("fx_all");
    fx.select (Kind::layer, 2);
    save ("fx_layer");
    press (fx, "Fold Particles");
    save ("fx_particles");
    fx.select (Kind::well);
    save ("fx_well");
    fx.select (Kind::fog);
    save ("fx_fog");
    fx.select (Kind::strings);
    save ("fx_strings");
    fx.select (Kind::glass);
    save ("fx_glass");
    fx.select (Kind::all);
    save ("fx_all_again");
    press (fx, "Sound presets");
    save ("fx_sounds");
    press (fx, "Sound presets");
    save ("fx_all_closed");
    press (fx, "Room presets");
    save ("fx_rooms");
}

// By name only (it opens a window): how the problems look in the windows, for the eye. `first`: a
// sample cut to the limit in A (the title row) and a missing file in B; `second`: nothing loaded
// and a file that is not audio (the empty window).
void testProblemShots()
{
    const double rate = 48000.0;
    const auto temp = juce::File::getSpecialLocation (juce::File::tempDirectory);
    const auto shots = [&] (GssAudioProcessor& p, const juce::String& name) {
        std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
        auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
        CHECK (e != nullptr);
        if (e == nullptr)
            return;
        juce::DocumentWindow window ("gss problem shots", juce::Colours::black, 0);
        window.setUsingNativeTitleBar (true);
        window.setContentNonOwned (editor.get(), true);
        window.setVisible (true);
        Player play { p, {}, {} };
        const auto pump = [&] (double seconds) {
            const double until = juce::Time::getMillisecondCounterHiRes() + seconds * 1000.0;
            while (juce::Time::getMillisecondCounterHiRes() < until)
            {
                play.run (1);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (4);
            }
        };
        pump (1.5);
        juce::Image s;
        if (e->gpuViewActive())
        {
            e->requestGpuSnapshot();
            for (int i = 0; i < 100 && ! e->takeGpuSnapshot (s); ++i)
                pump (0.02);
        }
        const float scale = s.isValid() ? static_cast<float> (s.getWidth()) / static_cast<float> (std::max (1, editor->getWidth())) : 1.0f;
        const auto ui = editor->createComponentSnapshot (editor->getLocalBounds(), true, scale);
        juce::Image full (juce::Image::ARGB, ui.getWidth(), ui.getHeight(), true, juce::SoftwareImageType());
        {
            juce::Graphics g (full);
            if (s.isValid())
                g.drawImageAt (s.convertedToFormat (juce::Image::ARGB), 0, 0);
            g.drawImageAt (ui.convertedToFormat (juce::Image::ARGB), 0, 0);
        }
        const auto out = temp.getChildFile ("gss_ui_" + name + ".png");
        out.deleteFile();
        juce::FileOutputStream stream (out);
        juce::PNGImageFormat().writeImageToStream (full, stream);
        std::printf ("  saved %s\n", out.getFullPathName().toRawUTF8());
    };
    {
        GssAudioProcessor p;
        prepare (p, rate);
        const double sourceRate = 8000.0;
        juce::AudioBuffer<float> longTake (1, static_cast<int> (190.0 * sourceRate));
        for (int i = 0; i < longTake.getNumSamples(); ++i)
            longTake.setSample (0, i, 0.2f * static_cast<float> (std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * i / sourceRate)));
        p.loadSampleForTests (longTake, sourceRate, "field recording 2026-10-03");
        CHECK (waitForBuilds (p, 1));
        const auto nowhere = temp.getChildFile ("gss_plugin_test_shot_nowhere.wav");
        nowhere.deleteFile();
        p.loadSample (nowhere, GssAudioProcessor::slotB);
        CHECK (waitForBuilds (p, 2));
        shots (p, "problem_first");
    }
    {
        GssAudioProcessor p;
        prepare (p, rate);
        const auto notAudio = temp.getChildFile ("gss_plugin_test_shot_notes.wav");
        notAudio.replaceWithText ("this is not a wave file");
        p.loadSample (notAudio);
        CHECK (waitForBuilds (p, 1));
        shots (p, "problem_second");
        notAudio.deleteFile();
    }
}

// What the host is told (2026-11-10). The parameters whose change analyses the sample again or
// builds the instrument anew are not for automation (a ramp would be a build per step; the
// controls still set them and projects keep them). The tail: the release, and the room's ring.
void testHostFacts()
{
    GssAudioProcessor p;
    for (const char* id : { "keyRoot", "keyMode", "sampleKey", "sampleKeyB", "align", "alignB", "layerMode", "layers", "snapSpeed", "pitchRandom" })
    {
        auto* parameter = p.getState().getParameter (id);
        CHECK (parameter != nullptr && ! parameter->isAutomatable());
    }
    for (const char* id : { "shape", "position", "mixB", "layer1Volume", "release", "fogAmount", "filterCutoff", "quality" })
    {
        auto* parameter = p.getState().getParameter (id);
        CHECK (parameter != nullptr && parameter->isAutomatable());
    }
    int fixed = 0;
    for (auto* parameter : p.getParameters())
        fixed += parameter->isAutomatable() ? 0 : 1;
    CHECK (fixed == 10);

    prepare (p, 48000.0);
    setParameter (p, "release", 0.5f);
    CHECK (std::abs (p.getTailLengthSeconds() - 0.5) < 1e-6);
    // The fog rings on after the release (7 s at its tail's half, 28 s at its longest).
    setParameter (p, "fogOn", 1.0f);
    CHECK (std::abs (p.getTailLengthSeconds() - 7.5) < 1e-3);
    setParameter (p, "fogTail", 100.0f);
    CHECK (std::abs (p.getTailLengthSeconds() - 28.5) < 1e-3);
    // Off (its amount kept): only the release.
    setParameter (p, "fogOn", 0.0f);
    CHECK (std::abs (p.getTailLengthSeconds() - 0.5) < 1e-6);
    // The strings (E2 the longest, about 4.2 s at Decay's half).
    setParameter (p, "stringsOn", 1.0f);
    CHECK (p.getTailLengthSeconds() > 4.6 && p.getTailLengthSeconds() < 4.8);
    setParameter (p, "release", 2.0f);
    CHECK (p.getTailLengthSeconds() > 6.1 && p.getTailLengthSeconds() < 6.3);
}

// The rate changes while a slot is analysed for the old one: that slot, published after the
// change, is not played (wrong pitch and timing); the one for the new rate is.
void testRateChangeDuringAnalysis()
{
    GssAudioProcessor p;
    prepare (p, 48000.0);
    setParameter (p, "keyRoot", 9.0f);
    p.holdAnalysisForTests (Stop::publish, true);
    p.loadSampleForTests (testSample (48000.0), 48000.0, "test tones");
    CHECK (p.waitForAnalysisStopForTests (Stop::publish));  // built for 48 kHz, not handed over yet
    p.releaseResources();
    prepare (p, 44100.0);
    p.holdAnalysisForTests (Stop::idle, true);
    p.holdAnalysisForTests (Stop::publish, false);
    CHECK (p.waitForAnalysisStopForTests (Stop::idle));  // handed over; the 44.1 kHz build not begun
    std::printf ("  plug-in, 44.1 kHz while analysing at 48: %s\n", p.getStatus().text.toRawUTF8());
    CHECK (p.getStatus().builds == 1 && p.getStatus().text.contains ("48.0 kHz"));
    Player stale { p, {}, {} };
    stale.run (100, { { 0, on (69) } });
    CHECK (stale.peak() == 0.0f);
    p.holdAnalysisForTests (Stop::idle, false);
    CHECK (waitForBuilds (p, 2));
    CHECK (p.getStatus().text.contains ("44.1 kHz"));
    Player fresh { p, {}, {} };
    fresh.run (200, { { 0, on (69) } });
    CHECK (fresh.rmsDb (static_cast<std::size_t> (0.3 * 44100), fresh.left.size()) > -40.0);
}

// The layers' own controls (stage 3, S3-1): all muted is silence (their attacks too); one
// soloed is quieter than all of them; soloed and muted is silence; an offset changes what
// plays; the controls are saved with the project.
void testLayerControls()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    setParameter (p, "keyRoot", 9.0f);
    p.loadSampleForTests (testSample (rate), rate, "test tones");
    CHECK (waitForBuilds (p, 1));
    const int second = static_cast<int> (rate) / block;
    const auto play = [&] {
        Player x { p, {}, {} };
        x.run (second, { { 0, on (69) } });
        x.run (second / 2, { { 0, off (69) } });
        Player rest { p, {}, {} };
        rest.run (second / 4);  // the release's last samples (the latency): not into the next one
        return x;
    };
    const auto reset = [&] {
        for (int k = 1; k <= GssAudioProcessor::layerControls; ++k)
        {
            const juce::String n = "layer" + juce::String (k);
            setParameter (p, (n + "Mute").toRawUTF8(), 0.0f);
            setParameter (p, (n + "Solo").toRawUTF8(), 0.0f);
            setParameter (p, (n + "Offset").toRawUTF8(), 0.0f);
        }
    };
    const Player all = play();
    const double allDb = all.rmsDb (static_cast<std::size_t> (0.2 * rate), static_cast<std::size_t> (rate));
    for (int k = 1; k <= GssAudioProcessor::layerControls; ++k)
        setParameter (p, ("layer" + juce::String (k) + "Mute").toRawUTF8(), 1.0f);
    const Player none = play();
    reset();
    setParameter (p, "layer6Solo", 1.0f);  // the brightest: the noise hits, a small part of the power
    const Player solo = play();
    const double soloDb = solo.rmsDb (static_cast<std::size_t> (0.2 * rate), static_cast<std::size_t> (rate));
    setParameter (p, "layer6Mute", 1.0f);
    const Player soloMuted = play();
    reset();
    setParameter (p, "layer1Offset", 0.5f);
    const Player offset = play();
    // The dark layer half a second late at position 0: its share of the tone (220 Hz) reads before
    // the sample's start for the first half second (the other layers hold some of it too).
    const auto at = [rate] (double seconds) { return static_cast<std::size_t> (seconds * rate); };
    const double toneEarly = offset.toneDb (at (0.1), at (0.4), rate, 220.0), toneLater = offset.toneDb (at (0.7), at (1.0), rate, 220.0);
    const double plainEarly = all.toneDb (at (0.1), at (0.4), rate, 220.0), plainLater = all.toneDb (at (0.7), at (1.0), rate, 220.0);
    std::printf ("  plug-in layers: all %.1f dBFS, all muted peak %.2g, layer 6 alone %.1f dBFS, soloed and muted peak %.2g; "
                 "220 Hz with the dark layer 0.5 s late %.0f / %.0f dB (before / after 0.5 s; all on time %.0f / %.0f)\n", allDb,
                 static_cast<double> (none.peak()), soloDb, static_cast<double> (soloMuted.peak()), toneEarly, toneLater, plainEarly, plainLater);
    CHECK (none.peak() == 0.0f && soloMuted.peak() == 0.0f && soloDb < allDb - 1.0 && soloDb > -80.0);
    CHECK (plainEarly - toneEarly > 3.0 && std::abs (toneLater - plainLater) < 3.0);
    // Saved and restored.
    setParameter (p, "playheadMode", 1.0f);
    setParameter (p, "layer3Speed", 2.0f);
    juce::MemoryBlock saved;
    p.getStateInformation (saved);
    GssAudioProcessor restored;
    restored.setStateInformation (saved.getData(), static_cast<int> (saved.getSize()));
    const auto value = [&] (const char* id) {
        auto* parameter = restored.getState().getParameter (id);
        return parameter->convertFrom0to1 (parameter->getValue());
    };
    CHECK (value ("playheadMode") == 1.0f && std::abs (value ("layer3Speed") - 2.0f) < 1e-3f && std::abs (value ("layer1Offset") - 0.5f) < 1e-3f);
}

// Layers past the eighth (2026-11-10, their own switches): their mutes and solos reach the
// sound; with fewer layers than a layer's number its switches are nobody's.
void testLayersPastEight()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    setParameter (p, "keyRoot", 9.0f);
    setParameter (p, "fixedSeed", 1.0f);
    p.loadSampleForTests (testSample (rate), rate, "test tones");
    CHECK (waitForBuilds (p, 1));
    const int second = static_cast<int> (rate) / block;
    const auto play = [&] {
        Player x { p, {}, {} };
        x.run (second, { { 0, on (69) } });
        x.run (second / 2, { { 0, off (69) } });
        Player rest { p, {}, {} };
        rest.run (second / 4);
        return x;
    };
    const auto layersTo = [&] (float n) {
        const int before = p.getStatus().builds;
        setParameter (p, "layers", n);
        return waitForBuilds (p, before + 1);
    };
    const auto every = [&] (const char* what, int to, float v) {
        for (int k = 1; k <= to; ++k)
            setParameter (p, ("layer" + juce::String (k) + what).toRawUTF8(), v);
    };
    const auto db = [rate] (const Player& x) { return x.rmsDb (static_cast<std::size_t> (0.2 * rate), static_cast<std::size_t> (rate)); };
    CHECK (layersTo (10.0f));
    const Player all = play();
    every ("Mute", 8, 1.0f);
    const Player topTwo = play();  // (the ninth and tenth alone: heard, so the next one's silence is their mutes')
    every ("Mute", 10, 1.0f);
    const Player none = play();
    every ("Mute", 10, 0.0f);
    setParameter (p, "layer10Solo", 1.0f);
    const Player top = play();
    setParameter (p, "layer10Mute", 1.0f);
    const Player topMuted = play();
    every ("Mute", 10, 0.0f);
    every ("Solo", 10, 0.0f);
    // Six layers: the ninth's and the sixteenth's switches change nothing.
    CHECK (layersTo (6.0f));
    const Player six = play();
    for (const char* id : { "layer9Mute", "layer9Solo", "layer16Mute", "layer16Solo" })
        setParameter (p, id, 1.0f);
    const Player sixWith = play();
    std::printf ("  ten layers: all %.1f dBFS, the top two alone %.1f, all muted peak %.2g, the tenth alone %.1f, soloed and muted peak %.2g; "
                 "six layers %.1f dBFS, with the ninth's and sixteenth's switches on %.1f\n", db (all), db (topTwo), static_cast<double> (none.peak()), db (top),
                 static_cast<double> (topMuted.peak()), db (six), db (sixWith));
    CHECK (topTwo.peak() > 0.0f && db (topTwo) < db (all) - 1.0 && none.peak() == 0.0f);
    CHECK (top.peak() > 0.0f && db (top) < db (all) - 1.0 && topMuted.peak() == 0.0f);
    CHECK (sixWith.peak() > 0.0f && std::abs (db (sixWith) - db (six)) < 0.5);
}

// By name only (2026-11-10): what sixteen layers cost beside eight with every layer's prism on,
// three copies each: the process's private memory, whether the voices' limit held copies back,
// and how long four held notes take to render (offline, the helpers waited for).
void testSixteenLayersLoad()
{
    const double rate = 48000.0;
    for (const int layers : { 8, 16 })
        for (const bool prisms : { false, true })
        {
            const double start = ::privateMb();
            GssAudioProcessor p;
            p.setNonRealtime (true);
            prepare (p, rate);
            p.loadSampleForTests (testSample (rate), rate, "test tones");
            CHECK (waitForBuilds (p, 1));
            int before = p.getStatus().builds;
            setParameter (p, "layers", static_cast<float> (layers));
            CHECK (waitForBuilds (p, before + 1));
            if (prisms)
            {
                before = p.getStatus().builds;
                for (int k = 1; k <= layers; ++k)
                {
                    setParameter (p, ("layer" + juce::String (k) + "Prism").toRawUTF8(), 5.0f);
                    setParameter (p, ("layer" + juce::String (k) + "PrismOn").toRawUTF8(), 1.0f);
                }
                waitForBuilds (p, before + 1);
            }
            const double built = ::privateMb();
            Player x { p, {}, {} };
            const int blocks = static_cast<int> (3.0 * rate) / block;
            const double t0 = juce::Time::getMillisecondCounterHiRes();
            x.run (1, { { 0, on (57) } });
            x.run (1, { { 0, on (61) } });
            x.run (1, { { 0, on (64) } });
            x.run (blocks, { { 0, on (69) } });
            const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
            const auto status = p.getStatus();
            std::printf ("  %2d layers, prisms %s: +%.0f MB built, +%.0f MB playing four notes; 3 s rendered in %.2f s (%.0f %% of real time), %.1f dBFS; %s%s%s\n", layers,
                         prisms ? "on (3 copies each)" : "off", built - start, ::privateMb() - start, ms / 1000.0, ms / 30.0,
                         x.rmsDb (static_cast<std::size_t> (0.5 * rate), x.left.size()), status.text.toRawUTF8(), status.problem.isEmpty() ? "" : " | ", status.problem.toRawUTF8());
        }
}

// Stage 3, the playhead controls: hold keeps the shown playhead where the note started; the
// layers' random offsets draw them apart; the dice puts the layer knobs within their ranges (the
// same for the same seed) and reset puts them back; the grains' randoms reach the grains.
void testPlayheadControls()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    setParameter (p, "keyRoot", 9.0f);
    p.loadSampleForTests (testSample (rate), rate, "test tones");
    CHECK (waitForBuilds (p, 1));
    const int second = static_cast<int> (rate) / block;
    const auto release = [&] (Player& x) {
        x.run (second / 2, { { 0, off (69) } });
    };
    // Hold, from a quarter of the sample (1 s).
    setParameter (p, "playheadMode", 2.0f);
    setParameter (p, "position", 25.0f);
    Player held { p, {}, {} };
    held.run (second / 2, { { 0, on (69) } });
    const auto first = p.getPlayheads();
    held.run (second / 2);
    const auto later = p.getPlayheads();
    release (held);
    std::printf ("  plug-in hold: the playhead at %.3f s, half a second later %.3f s\n", first.main, later.main);
    CHECK (first.layers == 6 && first.main == later.main && std::abs (first.main - 1.0) < 1e-9 && held.rmsDb (0, held.left.size()) > -40.0);
    // The layers drawn apart by up to half a second each note.
    setParameter (p, "playheadMode", 0.0f);
    setParameter (p, "layerRandomOffset", 0.5f);
    Player apart { p, {}, {} };
    apart.run (second / 2, { { 0, on (69) } });
    const auto heads = p.getPlayheads();
    release (apart);
    bool within = heads.layers == 6, distinct = true;
    for (int k = 0; k < heads.layers; ++k)
    {
        within = within && std::abs (heads.at[k] - heads.main) <= 0.5 + 1e-9;
        for (int j = 0; j < k; ++j)
            distinct = distinct && heads.at[j] != heads.at[k];
    }
    std::printf ("  plug-in layer random offset 0.5 s: main %.3f s, layers %.3f %.3f %.3f %.3f %.3f %.3f\n", heads.main, heads.at[0], heads.at[1],
                 heads.at[2], heads.at[3], heads.at[4], heads.at[5]);
    CHECK (within && distinct);
    setParameter (p, "layerRandomOffset", 0.0f);

    // The dice and reset.
    const auto value = [&] (const juce::String& id) {
        auto* parameter = p.getState().getParameter (id);
        return parameter->convertFrom0to1 (parameter->getValue());
    };
    const auto knobs = [&] {
        std::vector<float> v;
        for (int k = 1; k <= GssAudioProcessor::layerControls; ++k)
            for (const char* what : { "Offset", "Speed", "Spray" })
                v.push_back (value ("layer" + juce::String (k) + what));
        return v;
    };
    setParameter (p, "layer2Freeze", 1.0f);
    setParameter (p, "layerRandomSpeed", 0.5f);
    p.randomizeLayers (7);
    const auto rolled = knobs();
    bool inRange = true, moved = false;
    for (std::size_t i = 0; i < rolled.size(); ++i)
    {
        const float v = rolled[i];
        inRange = inRange && (i % 3 == 0 ? v >= -1.0f && v <= 1.0f : v >= 0.5f - 1e-3f && v <= 2.0f + 1e-3f);
        moved = moved || v != (i % 3 == 0 ? 0.0f : 1.0f);
    }
    p.resetLayers();
    const auto back = knobs();
    bool defaults = value ("layer2Freeze") == 0.0f && value ("layerRandomSpeed") == 0.0f;  // (reset: the random amounts too)
    for (std::size_t i = 0; i < back.size(); ++i)
        defaults = defaults && std::abs (back[i] - (i % 3 == 0 ? 0.0f : 1.0f)) < 1e-6f;
    p.randomizeLayers (7);
    CHECK (inRange && moved && defaults && knobs() == rolled);
    p.resetLayers();

    // The grains' randoms reach them: the same render with them at their defaults, another with them set.
    const auto render = [&] {
        p.reset();
        Player x { p, {}, {} };
        x.run (second, { { 0, on (69) } });
        release (x);
        return x.left;
    };
    setParameter (p, "position", 0.0f);
    setParameter (p, "shape", 0.3f);
    const auto plain = render();
    const auto again = render();
    bool allDiffer = true;
    for (const char* id : { "grainEnvelope", "grainSkew", "grainSkewRandom", "lengthJitter", "volumeRandom", "panRandom", "reverseChance", "octaveChance" })
    {
        auto* parameter = p.getState().getParameter (id);
        const float before = parameter->getValue();
        parameter->setValueNotifyingHost (before > 0.5f ? 0.1f : 0.9f);
        const bool differs = render() != plain;
        if (! differs)
            std::printf ("  plug-in: %s changes nothing\n", id);
        allDiffer = allDiffer && differs;
        parameter->setValueNotifyingHost (before);
    }
    std::printf ("  plug-in grain randoms: a render repeats %s, each random changes it %s\n", plain == again ? "yes" : "NO", allDiffer ? "yes" : "NO");
    CHECK (plain == again && allDiffer && render() == plain);
}

// The sample's own key (S3-2): a progression in C major (I IV V I, 2 s each) played in A
// major. Detected (confidently) and aligned relatively: moved down three semitones (C E G ->
// A C# E: A3 sounds); set by hand to D major: moved down five (C E G in D major -> B E G -> F# B
// D: F#3 sounds); no shift: snapped as it is (C E G -> C# E F#: F#4 sounds, no A3). Each change
// builds the slot again; the status says what was done.
void testSampleKey()
{
    const double rate = 48000.0;
    const int chords[4][3] { { 60, 64, 67 }, { 65, 69, 72 }, { 67, 71, 74 }, { 60, 64, 67 } };
    juce::AudioBuffer<float> audio (2, static_cast<int> (8.0 * rate));
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        const double t = std::fmod (i / rate, 2.0);
        double x = 0.0;
        for (int m : chords[static_cast<int> (i / (2.0 * rate))])
            x += 0.1 * std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * std::exp2 ((m - 69) / 12.0) * t);
        audio.setSample (0, i, static_cast<float> (x));
        audio.setSample (1, i, static_cast<float> (x));
    }
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    setParameter (p, "keyRoot", 9.0f);
    p.loadSampleForTests (audio, rate, "C major");
    CHECK (waitForBuilds (p, 1));
    const int second = static_cast<int> (rate) / block;
    const auto play = [&] {
        p.reset();
        Player x { p, {}, {} };
        x.run (second, { { 0, on (69) } });
        x.run (second / 2, { { 0, off (69) } });
        return x;
    };
    const auto at = [rate] (double seconds) { return static_cast<std::size_t> (seconds * rate); };
    const auto tones = [&] (const Player& x, const char* what) {
        const double a3 = x.toneDb (at (0.3), at (1.0), rate, 220.0), fs3 = x.toneDb (at (0.3), at (1.0), rate, 185.0);
        const double fs4 = x.toneDb (at (0.3), at (1.0), rate, 369.99);
        std::printf ("  plug-in sample key, %s: A3 %.0f dB, F#3 %.0f dB, F#4 %.0f dB; %s\n", what, a3, fs3, fs4, p.getStatus().text.toRawUTF8());
        return std::array<double, 3> { a3, fs3, fs4 };
    };
    const auto detected = tones (play(), "detected");
    const bool detectedText = p.getStatus().text.contains ("sample in C major (detected") && p.getStatus().text.contains ("moved -3 st");
    setParameter (p, "sampleKey", 5.0f);  // D major
    CHECK (waitForBuilds (p, 2));
    const auto set = tones (play(), "set to D major");
    const bool setText = p.getStatus().text.contains ("sample in D major (set)") && p.getStatus().text.contains ("moved -5 st");
    setParameter (p, "sampleKey", 0.0f);
    setParameter (p, "align", 2.0f);  // no shift
    CHECK (waitForBuilds (p, 3));
    for (int i = 0; i < 3000 && ! (p.getStatus().text.contains ("not shifted") && ! p.getStatus().busy); ++i)  // (one build or two)
        waitForBuilds (p, p.getStatus().builds);
    const auto none = tones (play(), "no shift");
    const bool noneText = p.getStatus().text.contains ("not shifted");
    CHECK (detectedText && setText && noneText);
    CHECK (detected[0] > detected[2] + 15.0 && set[1] > set[0] + 15.0 && none[2] > none[0] + 15.0);
    CHECK (p.getOverview() != nullptr && p.getOverview()->keyInfo.contains ("not shifted"));
}

// The overview for the visualization (S3-8): the whole spectrum in semitone rows (each tone in
// its row, the rows two away 20 dB lower or more, the bass's too, where a bin is wider than a
// semitone; a tone only in the second half absent from the first); each layer's place in pitch
// (dark to bright: in the analysis's order, measured a little differently, so within a semitone;
// the lowest at the low tones, the highest at the high one); the key
// its lines show (the sample's own key when it is moved into the target key, else the target key).
void testOverviewSpectrum()
{
    const double rate = 48000.0;
    const int n = static_cast<int> (4.0 * rate);
    juce::AudioBuffer<float> audio (2, n);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / rate, w = 2.0 * juce::MathConstants<double>::pi;
        const double x = 0.1 * std::sin (w * 55.0 * t) + 0.1 * std::sin (w * 110.0 * t) + (t >= 2.0 ? 0.1 * std::sin (w * 1760.0 * t) : 0.0);
        audio.setSample (0, i, static_cast<float> (x));
        audio.setSample (1, i, static_cast<float> (x));
    }
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    setParameter (p, "keyRoot", 9.0f);    // A major
    setParameter (p, "sampleKey", 1.0f);  // the sample in C major (set), moved relatively
    p.loadSampleForTests (audio, rate, "tones");
    CHECK (waitForBuilds (p, 1));
    using O = GssAudioProcessor::Overview;
    auto o = p.getOverview();
    const bool sized = o != nullptr && o->spectrum.size() == static_cast<std::size_t> (O::noteRows) * O::columns
                    && o->layers > 0 && o->layerCentreNote.size() == static_cast<std::size_t> (o->layers)
                    && o->layerLowNote.size() == o->layerCentreNote.size() && o->layerHighNote.size() == o->layerCentreNote.size();
    CHECK (sized);
    if (! sized)
        return;
    // A row's mean level (0..1 over 60 dB) over columns [from, to).
    const auto level = [&] (int midi, int from, int to) {
        const int row = midi - O::noteLow;
        if (row < 0 || row >= O::noteRows)
            return 0.0;
        double sum = 0.0;
        for (int c = from; c < to; ++c)
            sum += o->spectrum[static_cast<std::size_t> (row) * O::columns + static_cast<std::size_t> (c)];
        return sum / (to - from);
    };
    const int late = O::columns / 2 + 20, end = O::columns - 10, early = O::columns / 2 - 20;
    bool rowsRight = true;
    for (int midi : { 33, 45, 93 })  // A1 55 Hz, A2 110 Hz, A6 1760 Hz
    {
        const double at = level (midi, late, end), around = std::max (level (midi - 2, late, end), level (midi + 2, late, end));
        std::printf ("  overview spectrum: MIDI %d %.0f dB, two rows away %.0f dB\n", midi, (at - 1.0) * 60.0, (around - 1.0) * 60.0);
        rowsRight = rowsRight && at - around >= 20.0 / 60.0;
    }
    const double absent = level (93, 10, early), present = level (93, late, end);
    std::printf ("  overview spectrum: A6 in the first half %.0f dB, in the second %.0f dB\n", (absent - 1.0) * 60.0, (present - 1.0) * 60.0);
    bool ordered = true;
    for (int k = 1; k < o->layers; ++k)
        ordered = ordered && o->layerCentreNote[static_cast<std::size_t> (k)] >= o->layerCentreNote[static_cast<std::size_t> (k - 1)] - 1.0f;
    bool spans = true;
    for (int k = 0; k < o->layers; ++k)
        spans = spans && o->layerLowNote[static_cast<std::size_t> (k)] <= o->layerCentreNote[static_cast<std::size_t> (k)]
             && o->layerCentreNote[static_cast<std::size_t> (k)] <= o->layerHighNote[static_cast<std::size_t> (k)];
    const float lowest = o->layerCentreNote.front(), highest = o->layerCentreNote.back();
    std::printf ("  overview layers: %d, centres %.1f .. %.1f (MIDI):", o->layers, lowest, highest);
    for (int k = 0; k < o->layers; ++k)
        std::printf (" [%.1f %.1f %.1f]", o->layerLowNote[static_cast<std::size_t> (k)], o->layerCentreNote[static_cast<std::size_t> (k)],
                     o->layerHighNote[static_cast<std::size_t> (k)]);
    std::printf ("\n");
    const bool keyMoved = o->keyShown.rootPc == 0 && o->keyShown.mode == gss::Mode::major;  // its own key, C major
    // Not moved: the target key.
    setParameter (p, "align", 2.0f);
    for (int i = 0; i < 3000 && ! (p.getStatus().text.contains ("not shifted") && ! p.getStatus().busy); ++i)
        waitForBuilds (p, p.getStatus().builds);
    o = p.getOverview();
    const bool keyTarget = o != nullptr && o->keyShown.rootPc == 9 && o->keyShown.mode == gss::Mode::major;
    std::printf ("  overview key lines: moved %s, not moved %s\n", keyMoved ? "C major" : "WRONG", keyTarget ? "A major" : "WRONG");
    CHECK (rowsRight && present - absent >= 30.0 / 60.0);
    CHECK (ordered && spans && lowest < 52.0f && highest > 85.0f);
    CHECK (keyMoved && keyTarget);
}

// The visualization's model (S3-8, VisualModel.h), without a GPU: the light from warm to cool
// and the layers along it by rank; the pitch axis; the beads (as many as the approved sample had
// for its area, mostly on the spectrum's lines and the key lines, the same every time); the
// glint band (follows the mouse with 0.12 s, sweeps on its own when idle); where particles
// light the window (a grain: narrow and as tall as its layer's range; a tile: as wide as the
// source time it reads and a semitone tall; narrow bands glide onto the key line; an attack:
// the whole height, a flash).
void testVisualModel()
{
    using namespace gssvis;
    using O = GssAudioProcessor::Overview;
    const Rgb warm = lightAt (0.0f), cool = lightAt (1.0f), middle = lightAt (0.6f);
    const bool palette = std::abs (warm.g - 200.0f / 255.0f) < 1e-4f && std::abs (cool.b - 1.0f) < 1e-4f && warm.b < middle.b && middle.r > cool.r
                      && layerLight (0, 6) == 0.0f && layerLight (5, 6) == 1.0f && layerLight (0, 1) == 0.5f;
    const bool axis = noteToY (noteBottom) == 0.0f && noteToY (noteTop) == 1.0f && std::abs (yToNote (noteToY (69.0f)) - 69.0f) < 1e-4f;

    // An overview with one line (A4 all along), in A major.
    O o;
    o.seconds = 10.0;
    o.layers = 2;
    o.spectrum.assign (static_cast<std::size_t> (O::noteRows) * O::columns, 0.0f);
    for (int c = 0; c < O::columns; ++c)
        o.spectrum[static_cast<std::size_t> (69 - O::noteLow) * O::columns + static_cast<std::size_t> (c)] = 1.0f;
    o.layerLowNote = { 40.0f, 70.0f };
    o.layerHighNote = { 60.0f, 90.0f };
    o.layerCentreNote = { 50.0f, 80.0f };
    o.keyShown = gss::Key { 9, gss::Mode::major };
    const auto beads = layBeads (o, 582.0f, 190.0f, 0.6f), again = layBeads (o, 582.0f, 190.0f, 0.6f), other = layBeads (o, 582.0f, 190.0f, 0.6f, 8);
    std::size_t onLines = 0, onA4 = 0;
    const float a4 = noteToY (69.0f), px = 1.0f / 190.0f;
    for (const auto& b : beads)
    {
        onLines += b.strand > 0.3f || b.keyLine > 0.2f ? 1 : 0;
        onA4 += std::abs (b.y - a4) < px ? 1 : 0;
    }
    const bool same = beads.size() == again.size() && std::equal (beads.begin(), beads.end(), again.begin(), [] (const Bead& a, const Bead& b) {
        return a.x == b.x && a.y == b.y && a.factor == b.factor;
    });
    const bool differs = other.size() == beads.size() && ! (other.front().x == beads.front().x && other.front().y == beads.front().y);
    std::printf ("  visual model: %zu beads (want 13200), %.0f %% on lines, %zu on the A4 line; the same again %s, another seed differs %s\n",
                 beads.size(), 100.0 * static_cast<double> (onLines) / static_cast<double> (std::max<std::size_t> (1, beads.size())), onA4,
                 same ? "yes" : "NO", differs ? "yes" : "NO");
    const bool beadsRight = beads.size() == 13200 && onLines * 10 >= beads.size() * 7 && onA4 > 500 && same && differs;

    // The glint band: one over the editor, through the mouse (x - y * slope); away, it stays.
    GlintBand band;
    const double dt = 1.0 / 60.0;
    for (int i = 0; i < 30; ++i)
        band.follow (dt, true, 900.0f, 200.0f);  // target 900 - 90 = 810, from 520
    const float followed = band.bandX();
    for (int i = 0; i < 60; ++i)
        band.follow (dt, true, 900.0f, 200.0f);
    const float settled = band.bandX();
    for (int i = 0; i < 60 * 20; ++i)
        band.follow (dt, false, 0.0f, 0.0f);  // away: no sweep of its own
    const float stayed = band.bandX();
    const float across = band.across (100.0f, 50.0f, 1000.0f);  // (810 + 22.5 - 100) / 1000
    GlintBand fixed;
    const float atBand = fixed.at (520.0f, 0.0f), oneSigma = fixed.at (520.0f + GlintBand::sigmaPx, 0.0f),
                down = fixed.at (520.0f + 100.0f * GlintBand::slope, 100.0f);
    std::printf ("  visual model glint: after 0.5 s toward 810 at %.1f, then %.2f; 20 s away %.2f; across a slab %.4f; light at it %.2f, "
                 "a sigma off %.2f, down its slope %.2f\n", followed, settled, stayed, across, atBand, oneSigma, down);
    const bool glintRight = followed > 800.0f && std::abs (settled - 810.0f) < 0.05f && stayed == settled && std::abs (across - 0.7325f) < 1e-3f
                         && std::abs (atBand - 1.0f) < 1e-5f && std::abs (oneSigma - std::exp (-0.5f)) < 1e-4f && std::abs (down - 1.0f) < 1e-5f;

    // Footprints: a 1000 x 200 px window.
    const auto particle = [] (gss::Particle::Kind kind, int layer, float at, float span, float length, float lo, float hi) {
        gss::Particle p;
        p.kind = kind;
        p.layer = static_cast<std::int8_t> (layer);
        p.sourceSec = at;
        p.spanSec = span;
        p.lengthSec = length;
        p.loHz = lo;
        p.hiHz = hi;
        p.stamp = 0.0;
        return p;
    };
    const float semitone = std::exp2 (1.0f / 24.0f);
    Footprint grain, tile, snapped, unsnapped, attack, over;
    const bool g = footprintOf (particle (gss::Particle::Kind::grain, 0, 5.0f, 0.02f, 0.05f, 0.0f, 0.0f), 0.025, o, 1000.0f, 200.0f, 1.0f, grain);
    const bool ti = footprintOf (particle (gss::Particle::Kind::tile, 1, 4.0f, 0.8f, 0.8f, 440.0f / semitone, 440.0f * semitone), 0.4, o, 1000.0f, 200.0f,
                                 0.0f, tile);
    const float off = std::exp2 (0.3f / 12.0f);  // a band 0.3 semitones above A4
    const auto offA4 = particle (gss::Particle::Kind::tile, 1, 4.0f, 0.8f, 0.8f, 440.0f * off / semitone, 440.0f * off * semitone);
    const bool sn = footprintOf (offA4, 0.5, o, 1000.0f, 200.0f, 1.0f, snapped), un = footprintOf (offA4, 0.5, o, 1000.0f, 200.0f, 0.0f, unsnapped);
    const bool at = footprintOf (particle (gss::Particle::Kind::attack, -1, 2.0f, 0.0f, 0.0f, 0.0f, 0.0f), 0.1, o, 1000.0f, 200.0f, 1.0f, attack);
    const bool gone = footprintOf (particle (gss::Particle::Kind::grain, 0, 5.0f, 0.02f, 0.05f, 0.0f, 0.0f), 0.06, o, 1000.0f, 200.0f, 1.0f, over);
    const float noteSnapped = yToNote (1.0f - snapped.cy / 200.0f), noteUnsnapped = yToNote (1.0f - unsnapped.cy / 200.0f);
    std::printf ("  visual model footprints: grain %.1f x %.1f px (level %.2f), tile %.1f x %.1f px; a band at A4 +0.3 st snapped to %.2f, "
                 "unsnapped %.2f; attack %.0f px tall (level %.2f); a grain past its length %s\n", 2.0f * grain.hw, 2.0f * grain.hh, grain.level,
                 2.0f * tile.hw, 2.0f * tile.hh, noteSnapped, noteUnsnapped, 2.0f * attack.hh, attack.level, gone ? "SHOWN" : "gone");
    const bool footprints = g && ti && sn && un && at && ! gone && grain.hh > 10.0f * grain.hw && tile.hw > 10.0f * tile.hh
                         && std::abs (grain.level - 1.0f) < 1e-3f && std::abs (noteSnapped - 69.0f) < 0.01f && std::abs (noteUnsnapped - 69.3f) < 0.01f
                         && attack.attack && std::abs (attack.hh - 100.0f) < 1e-3f && std::abs (attack.level - std::exp (-0.1f / 0.12f)) < 1e-3f
                         && grain.light == 0.0f && tile.light == 1.0f;
    CHECK (palette && axis);
    CHECK (beadsRight);
    CHECK (glintRight);
    CHECK (footprints);
}

// The GPU view (S3-8) in a real window (only when asked for by name: it opens a window for two
// seconds): it switches itself on once the renderer draws; with a note sounding the window
// shows the slab (lighter than the editor round it) with lit beads in it. Without a GPU (or GL
// 3.2) it says so and is skipped. Saves the frame (gss_gpu_view.png in the temp folder).
void testGpuView()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    // (the default folds, SPACE's MOTION open too: its grid in the SPACE page's picture)
    p.setEditorFolds ((1 << 2) | (1 << 4) | (1 << 5) | (1 << 6) | (1 << 7) | (1 << 8));
    // (GSS_SHOT_THEME=light: the light look's pictures; its checks of brightness are the dark look's)
    struct BackToDark
    {
        ~BackToDark()
        {
            gss::settings::file().deleteFile();
            gssui::useTheme (gssui::Theme::dark());
        }
    } backToDark;
    if (juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_THEME", {}) == "light")
        gss::settings::set ("theme", "light");
    if (juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_SIMPLE", {}).isNotEmpty())
        gss::settings::set ("mode", "simple");
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    juce::DocumentWindow window ("gss GPU view test", juce::Colours::black, 0);
    window.setUsingNativeTitleBar (true);
    window.setContentNonOwned (editor.get(), true);
    window.setVisible (true);
    Player play { p, {}, {} };
    const auto pump = [&] (double seconds) {
        const double until = juce::Time::getMillisecondCounterHiRes() + seconds * 1000.0;
        while (juce::Time::getMillisecondCounterHiRes() < until)
        {
            play.run (1);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (4);
        }
    };
    play.run (1, { { 0, on (57) } });
    pump (2.0);
    const bool active = e->gpuViewActive();
    if (! active)
    {
        std::printf ("  GPU view: not on here (%s): skipped\n", e->gpuFailure().isNotEmpty() ? e->gpuFailure().toRawUTF8() : "no frame");
        window.clearContentComponent();
        return;
    }
    e->requestGpuSnapshot();
    juce::Image shot;
    for (int i = 0; i < 100 && ! e->takeGpuSnapshot (shot); ++i)
        pump (0.02);
    CHECK (shot.isValid());
    if (! shot.isValid())
    {
        window.clearContentComponent();
        return;
    }
    const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_gpu_view.png");
    file.deleteFile();
    {
        juce::FileOutputStream stream (file);
        juce::PNGImageFormat().writeImageToStream (shot, stream);
    }
    // With the components over it (the text, the controls), as the window shows it.
    {
        const float scale = static_cast<float> (shot.getWidth()) / static_cast<float> (std::max (1, editor->getWidth()));
        const auto ui = editor->createComponentSnapshot (editor->getLocalBounds(), true, scale);
        juce::Image full (juce::Image::ARGB, shot.getWidth(), shot.getHeight(), true, juce::SoftwareImageType());
        {
            juce::Graphics g (full);
            g.drawImageAt (shot.convertedToFormat (juce::Image::ARGB), 0, 0);
            g.drawImageAt (ui.convertedToFormat (juce::Image::ARGB), 0, 0);
        }
        std::printf ("  GPU view: the components' snapshot %d x %d (%s)\n", ui.getWidth(), ui.getHeight(), ui.hasAlphaChannel() ? "with alpha" : "opaque");
        const auto fullFile = file.getSiblingFile ("gss_gpu_view_full.png");
        fullFile.deleteFile();
        juce::FileOutputStream stream (fullFile);
        juce::PNGImageFormat().writeImageToStream (full, stream);
    }
    // The slab against the editor's background; lit beads (bright pixels) in it.
    const auto background = gssui::colours::background;
    int slab = 0, bright = 0, total = 0;
    for (int y = 0; y < shot.getHeight(); y += 2)
        for (int x = 0; x < shot.getWidth(); x += 2)
        {
            const auto c = shot.getPixelAt (x, y);
            ++total;
            const int diff = std::abs (c.getRed() - background.getRed()) + std::abs (c.getGreen() - background.getGreen())
                           + std::abs (c.getBlue() - background.getBlue());
            slab += diff > 6 ? 1 : 0;
            bright += c.getBrightness() > 0.55f ? 1 : 0;
        }
    std::printf ("  GPU view: on, %d frames; %d x %d px, %.0f %% not the background, %d bright pixels (of %d sampled); saved %s\n", e->gpuFrames(),
                 shot.getWidth(), shot.getHeight(), 100.0 * slab / std::max (1, total), bright, total, file.getFullPathName().toRawUTF8());
    CHECK (e->gpuFrames() > 30 && slab > total / 10 && bright > 40);

    // Stage 4 (the user's): the light as loud as the sound, the colour as strong as the snap.
    // Tiny grains (shape, density, length at their least) against all at their most; snap 0
    // against 100. Each: the window's light (its mean brightness) and its colour (the mean
    // chroma of its lit pixels), saved beside the first.
    const auto setNormalised = [&] (const char* id, float v) {
        auto* parameter = p.getState().getParameter (id);
        parameter->setValueNotifyingHost (v);
    };
    const auto look = [&] (const juce::String& name, double& light, double& chroma) {
        play.run (1, { { 0, off (57) } });  // (a fresh note each: the sample would end)
        play.run (1, { { 0, on (57) } });
        pump (1.5);
        e->requestGpuSnapshot();
        juce::Image s;
        for (int i = 0; i < 100 && ! e->takeGpuSnapshot (s); ++i)
            pump (0.02);
        light = chroma = 0.0;
        if (! s.isValid())
            return;
        const auto out = file.getSiblingFile ("gss_gpu_" + name + ".png");
        out.deleteFile();
        {
            juce::FileOutputStream stream (out);
            juce::PNGImageFormat().writeImageToStream (s, stream);
        }
        // The window: the top two thirds, inside the margins.
        double sum = 0.0, colour = 0.0;
        int n = 0, lit = 0;
        for (int y = s.getHeight() / 10; y < s.getHeight() * 2 / 3; y += 2)
            for (int x = s.getWidth() / 10; x < s.getWidth() * 9 / 10; x += 2)
            {
                const auto c = s.getPixelAt (x, y);
                sum += c.getBrightness();
                ++n;
                if (c.getBrightness() > 0.25f)
                {
                    colour += (std::max ({ c.getRed(), c.getGreen(), c.getBlue() }) - std::min ({ c.getRed(), c.getGreen(), c.getBlue() })) / 255.0;
                    ++lit;
                }
            }
        light = sum / std::max (1, n);
        chroma = colour / std::max (1, lit);
        std::printf ("    (%s: sound level %.4f, the window's light %.3f, its grains cover %.4f of it)\n", name.toRawUTF8(),
                     static_cast<double> (p.getSoundLevel()), static_cast<double> (e->windowLight (0)), static_cast<double> (e->windowCoverage (0)));
        light = e->windowLight (0);
    };
    double tinyLight = 0.0, tinyChroma = 0.0, fullLight = 0.0, fullChroma = 0.0, snap0Light = 0.0, snap0Chroma = 0.0, snap1Light = 0.0, snap1Chroma = 0.0;
    for (const char* id : { "shape", "density", "grainLength" })
        setNormalised (id, 0.0f);
    look ("tiny", tinyLight, tinyChroma);
    for (const char* id : { "shape", "density", "grainLength" })
        setNormalised (id, 1.0f);
    look ("full", fullLight, fullChroma);
    for (const char* id : { "shape", "density", "grainLength" })
        setNormalised (id, p.getState().getParameter (id)->getDefaultValue());
    setNormalised ("snap", 0.0f);
    look ("snap0", snap0Light, snap0Chroma);
    setNormalised ("snap", 1.0f);
    look ("snap100", snap1Light, snap1Chroma);
    std::printf ("  GPU view, light as the sound: tiny grains %.4f, all at their most %.4f; colour as the snap: snap 0 chroma %.3f, snap 100 %.3f "
                 "(saved gss_gpu_tiny / full / snap0 / snap100.png); sound level now %.4f\n",
                 tinyLight, fullLight, snap0Chroma, snap1Chroma, static_cast<double> (p.getSoundLevel()));
    CHECK (tinyLight < fullLight && snap0Chroma < snap1Chroma);
    // The layers' states (2026-11-07): layer 3 soloed and 5 muted; then layer 2's rail under the
    // mouse. Saved for a look (gss_gpu_layers_solo.png, gss_gpu_layers_hover.png).
    setParameter (p, "layer3Solo", 1.0f);
    setParameter (p, "layer5Mute", 1.0f);
    look ("layers_solo", snap1Light, snap1Chroma);
    setParameter (p, "layer3Solo", 0.0f);
    setParameter (p, "layer5Mute", 0.0f);
    e->sampleView().setHoveredLayerForTests (1);
    look ("layers_hover", snap1Light, snap1Chroma);
    e->sampleView().setHoveredLayerForTests (-1);
    // Classic (2026-11-07): its bands as rungs in the strip, at shape 0.5 and 0.8 (saved
    // gss_gpu_classic_05.png, gss_gpu_classic_08.png).
    setParameter (p, "layerMode", 1.0f);
    setParameter (p, "shape", 0.5f);
    look ("classic_05", snap1Light, snap1Chroma);
    setParameter (p, "shape", 0.8f);
    look ("classic_08", snap1Light, snap1Chroma);
    setParameter (p, "layerMode", 0.0f);
    // The SPACE page (2026-11-07): the room, the layers placed apart, the attacks in their own
    // place, a note sounding (saved gss_gpu_space.png, the controls drawn over it).
    {
        const float places[6][3] { { 0, 14, 20 }, { -50, 30, 22 }, { 46, 42, 26 }, { -70, 64, 30 }, { 66, 74, 28 }, { 4, 93, 40 } };
        for (int k = 0; k < 6; ++k)
        {
            const juce::String id = "layer" + juce::String (k + 1);
            setParameter (p, (id + "Pan").toRawUTF8(), places[k][0]);
            setParameter (p, (id + "Distance").toRawUTF8(), places[k][1]);
            setParameter (p, (id + "Spread").toRawUTF8(), places[k][2]);
        }
        setParameter (p, "attackOwnPlace", 1.0f);
        setParameter (p, "attackPan", 34.0f);
        setParameter (p, "attackDistance", 3.0f);
        setParameter (p, "attackSpread", 9.0f);
        // (Modern again: its instrument built anew first)
        pump (0.3);
        for (int i = 0; i < 200 && p.getStatus().busy; ++i)
            pump (0.05);
        pump (0.5);
        e->showPage (3);
        play.run (1, { { 0, off (57) } });
        play.run (1, { { 0, on (57) } });
        pump (1.5);
        e->requestGpuSnapshot();
        juce::Image s;
        for (int i = 0; i < 100 && ! e->takeGpuSnapshot (s); ++i)
            pump (0.02);
        if (s.isValid())
        {
            const float scale = static_cast<float> (s.getWidth()) / static_cast<float> (std::max (1, editor->getWidth()));
            const auto ui = editor->createComponentSnapshot (editor->getLocalBounds(), true, scale);
            juce::Image full (juce::Image::ARGB, s.getWidth(), s.getHeight(), true, juce::SoftwareImageType());
            {
                juce::Graphics g (full);
                g.drawImageAt (s.convertedToFormat (juce::Image::ARGB), 0, 0);
                g.drawImageAt (ui.convertedToFormat (juce::Image::ARGB), 0, 0);
            }
            const auto out = file.getSiblingFile ("gss_gpu_space.png");
            out.deleteFile();
            juce::FileOutputStream stream (out);
            juce::PNGImageFormat().writeImageToStream (full, stream);
            std::printf ("  GPU view: the SPACE page saved %s (A's light %.3f, sound level %.4f)\n", out.getFullPathName().toRawUTF8(),
                         static_cast<double> (e->windowLight (0)), static_cast<double> (p.getSoundLevel()));
        }
        // Its motions (2026-11-08): the Vortex scene, notes held in turn; the room's frames as
        // they cost through OpenGL (saved gss_gpu_space_motion.png); a few layers' material set
        // (stage 5c, the PROCESSING section open).
        e->chooseSceneForTests (2);
        setParameter (p, "layer1Stretch", 40.0f);
        setParameter (p, "layer2Stretch", -60.0f);
        setParameter (p, "layer2StretchMode", 1.0f);
        setParameter (p, "layer3Strip", static_cast<float> (gss::Strip::skeleton));
        setParameter (p, "layer3StripAmount", 70.0f);
        setParameter (p, "layer4Excite", 60.0f);
        setParameter (p, "layer1Disperse", 180.0f);  // (stage 5d: the particles too)
        setParameter (p, "layer1DisperseOrder", 1.0f);
        setParameter (p, "layer2Prism", static_cast<float> (gss::PrismChord::thirdFifth));
        setParameter (p, "layer3Doppler", 1.0f);
        play.run (1, { { 0, off (57) } });
        play.run (1, { { 0, on (57) } });
        pump (1.2);
        play.run (1, { { 0, off (57) } });
        play.run (1, { { 0, on (60) } });
        pump (1.3);
        e->requestGpuSnapshot();
        juce::Image moving;
        for (int i = 0; i < 100 && ! e->takeGpuSnapshot (moving); ++i)
            pump (0.02);
        if (moving.isValid())
        {
            const float scale = static_cast<float> (moving.getWidth()) / static_cast<float> (std::max (1, editor->getWidth()));
            const auto ui = editor->createComponentSnapshot (editor->getLocalBounds(), true, scale);
            juce::Image full (juce::Image::ARGB, moving.getWidth(), moving.getHeight(), true, juce::SoftwareImageType());
            {
                juce::Graphics g (full);
                g.drawImageAt (moving.convertedToFormat (juce::Image::ARGB), 0, 0);
                g.drawImageAt (ui.convertedToFormat (juce::Image::ARGB), 0, 0);
            }
            const auto out = file.getSiblingFile ("gss_gpu_space_motion.png");
            out.deleteFile();
            juce::FileOutputStream stream (out);
            juce::PNGImageFormat().writeImageToStream (full, stream);
        }
        auto& room = e->spaceView();
        std::printf ("  GPU view: the room moving (Vortex): a frame painted in %.2f ms through OpenGL, %d frames a second, %d motes\n", room.paintCost(),
                     room.frameRate(), room.motesShown());
        CHECK (room.motesShown() > 0 && room.frameRate() >= 30);
        play.run (1, { { 0, off (60) } });
        for (const char* id : { "layer1Stretch", "layer2Stretch", "layer2StretchMode", "layer3Strip", "layer4Excite", "layer1Disperse", "layer1DisperseOrder",
                                "layer2Prism", "layer3Doppler" })
            setParameter (p, id, 0.0f);
        e->chooseSceneForTests (0);
        // The room's objects on the FX page (2026-11-14: saved gss_gpu_fx.png): the well, the fog, the strings, a pane, a note sounding.
        if (! e->simpleMode())
        {
            for (const char* id : { "wellOn", "fogOn", "stringsOn", "glass1On" })
                setParameter (p, id, 1.0f);
            setParameter (p, "wellX", -45.0f);
            setParameter (p, "glass1X", 50.0f);
            e->showPage (4);
            play.run (1, { { 0, on (60) } });
            pump (1.2);
            e->requestGpuSnapshot();
            juce::Image objects;
            for (int i = 0; i < 100 && ! e->takeGpuSnapshot (objects); ++i)
                pump (0.02);
            if (objects.isValid())
            {
                const float scale = static_cast<float> (objects.getWidth()) / static_cast<float> (std::max (1, editor->getWidth()));
                const auto ui = editor->createComponentSnapshot (editor->getLocalBounds(), true, scale);
                juce::Image full (juce::Image::ARGB, objects.getWidth(), objects.getHeight(), true, juce::SoftwareImageType());
                {
                    juce::Graphics g (full);
                    g.drawImageAt (objects.convertedToFormat (juce::Image::ARGB), 0, 0);
                    g.drawImageAt (ui.convertedToFormat (juce::Image::ARGB), 0, 0);
                }
                const auto out = file.getSiblingFile ("gss_gpu_fx.png");
                out.deleteFile();
                juce::FileOutputStream stream (out);
                juce::PNGImageFormat().writeImageToStream (full, stream);
            }
            play.run (1, { { 0, off (60) } });
            for (const char* id : { "wellOn", "fogOn", "stringsOn", "glass1On", "wellX", "glass1X" })
                setParameter (p, id, 0.0f);
        }
        e->showPage (0);
    }
    setParameter (p, "layerMode", 0.0f);
    window.clearContentComponent();
}

// SPACE and FX redone (2026-11-09, docs/art/space_ui.html): GPU, by name only (it opens a window).
// A layered sound placed, moving, with effects and objects; each view saved for a look
// (gss_ui_*.png in the temp folder): SPACE's ALL LAYERS and a layer, FX's ALL LAYERS, a layer, the
// well, the glass, Classic's SPACE.
void testSpaceUiShots()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    juce::DocumentWindow window ("gss SPACE UI shots", juce::Colours::black, 0);
    window.setUsingNativeTitleBar (true);
    window.setContentNonOwned (editor.get(), true);
    window.setVisible (true);
    Player play { p, {}, {} };
    const auto pump = [&] (double seconds) {
        const double until = juce::Time::getMillisecondCounterHiRes() + seconds * 1000.0;
        while (juce::Time::getMillisecondCounterHiRes() < until)
        {
            play.run (1);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (4);
        }
    };
    const auto shot = [&] (const juce::String& name) {
        juce::Image s;
        if (e->gpuViewActive())
        {
            e->requestGpuSnapshot();
            for (int i = 0; i < 100 && ! e->takeGpuSnapshot (s); ++i)
                pump (0.02);
        }
        const float scale = s.isValid() ? static_cast<float> (s.getWidth()) / static_cast<float> (std::max (1, editor->getWidth())) : 1.0f;
        const auto ui = editor->createComponentSnapshot (editor->getLocalBounds(), true, scale);
        juce::Image full (juce::Image::ARGB, ui.getWidth(), ui.getHeight(), true, juce::SoftwareImageType());
        {
            juce::Graphics g (full);
            if (s.isValid())
                g.drawImageAt (s.convertedToFormat (juce::Image::ARGB), 0, 0);
            g.drawImageAt (ui.convertedToFormat (juce::Image::ARGB), 0, 0);
        }
        const auto out = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_ui_" + name + ".png");
        out.deleteFile();
        juce::FileOutputStream stream (out);
        juce::PNGImageFormat().writeImageToStream (full, stream);
        std::printf ("  saved %s\n", out.getFullPathName().toRawUTF8());
    };
    pump (1.0);
    // (the sample's scene: six layers placed apart, four moving, five effects, five objects)
    const float places[6][3] { { -40, 20, 28 }, { -12, 46, 20 }, { 30, 30, 26 }, { -55, 62, 22 }, { 45, 70, 24 }, { 8, 88, 30 } };
    const int motions[6][2] { { 2, 40 }, { 0, 50 }, { 1, 45 }, { 4, 60 }, { 0, 50 }, { 3, 60 } };
    for (int k = 0; k < 6; ++k)
    {
        const juce::String id = "layer" + juce::String (k + 1);
        setParameter (p, (id + "Pan").toRawUTF8(), places[k][0]);
        setParameter (p, (id + "Distance").toRawUTF8(), places[k][1]);
        setParameter (p, (id + "Spread").toRawUTF8(), places[k][2]);
        setParameter (p, (id + "Motion").toRawUTF8(), static_cast<float> (motions[k][0]));
        setParameter (p, (id + "MotionAmount").toRawUTF8(), static_cast<float> (motions[k][1]));
        setParameter (p, (id + "Clock").toRawUTF8(), 2.0f);
    }
    setParameter (p, "motionStagger", 30.0f);
    for (const char* id : { "layer1StretchOn", "layer2DisperseOn", "layer3PrismOn", "layer3StretchOn", "layer4StripOn", "layer5ExciteOn", "wellOn", "fogOn",
                            "stringsOn", "glass1On", "glass2On" })
        setParameter (p, id, 1.0f);
    setParameter (p, "layer2DisperseOrder", 1.0f);
    setParameter (p, "layer4StripAmount", 65.0f);
    setParameter (p, "layer5Excite", 60.0f);
    // (2026-11-09) the glitches on some layers, the black hole, the other kinds of glass
    for (const char* id : { "layer1RatchetOn", "layer2CrushOn", "layer3ZipOn", "layer4JumpOn", "glass3On" })
        setParameter (p, id, 1.0f);
    setParameter (p, "glass2Type", 2.0f);
    setParameter (p, "glass3Type", 4.0f);
    setParameter (p, "layer2CrushMode", 1.0f);
    e->showPage (3);
    play.run (1, { { 0, on (57) } });
    pump (1.6);
    shot ("space_all");
    auto& space = e->spaceControlsForTests (false);
    space.select (gssui::SpaceSelection::Kind::layer, 2);
    pump (0.8);
    shot ("space_layer");
    e->showPage (4);
    auto& fx = e->spaceControlsForTests (true);
    fx.select (gssui::SpaceSelection::Kind::all);
    pump (0.8);
    shot ("fx_all");
    fx.select (gssui::SpaceSelection::Kind::layer, 2);
    pump (0.8);
    shot ("fx_layer");
    fx.select (gssui::SpaceSelection::Kind::well);
    pump (0.8);
    shot ("fx_well");
    fx.select (gssui::SpaceSelection::Kind::glass);
    pump (0.8);
    shot ("fx_glass");
    // (2026-11-10) the factory presets behind their keys
    auto mouse = juce::Desktop::getInstance().getMainMouseSource();
    const auto press = [&] (gssui::SpaceControls& controls, const char* name) {
        if (auto* c = controls.controlForTests (name))
        {
            const auto at = c->getLocalBounds().getCentre().toFloat();
            c->mouseUp (juce::MouseEvent (mouse, at, juce::ModifierKeys(), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, c, c, juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1,
                                          false));
        }
        else
            std::printf ("  no control named %s\n", name);
        pump (0.8);
    };
    e->showPage (3);
    space.select (gssui::SpaceSelection::Kind::all);
    pump (0.5);
    press (space, "Presets");
    press (space, "Scene Vortex");
    shot ("space_presets");
    press (space, "Presets");
    e->showPage (4);
    fx.select (gssui::SpaceSelection::Kind::all);
    pump (0.5);
    press (fx, "Sound presets");
    shot ("fx_sounds");
    press (fx, "Room presets");
    shot ("fx_rooms");
    press (fx, "Room presets");
    fx.select (gssui::SpaceSelection::Kind::glass);
    pump (0.5);
    // (what a frame costs as it runs, no snapshot in between: the room's, the controls' in software)
    const auto measure = [&] (const char* what, int page) {
        e->showPage (page);
        pump (2.5);
        auto& controls = e->spaceControlsForTests (page == 4);
        juce::Image img (juce::Image::ARGB, 1200, gssui::SpaceControls::height, true, juce::SoftwareImageType());
        double ms = 0.0;
        for (int i = 0; i < 10; ++i)
        {
            img.clear (img.getBounds());
            const double began = juce::Time::getMillisecondCounterHiRes();
            {
                juce::Graphics g (img);
                controls.paintEntireComponent (g, true);
            }
            ms += juce::Time::getMillisecondCounterHiRes() - began;
        }
        std::printf ("  %s: the room %.2f ms a frame (%d a second, objects shown %.2f); the controls painted whole %.2f ms (software)\n", what,
                     e->spaceView().paintCost(), e->spaceView().frameRate(), static_cast<double> (e->spaceView().objectsShown()), ms / 10.0);
    };
    measure ("FX, a layer's glass", 4);
    e->spaceControlsForTests (false).select (gssui::SpaceSelection::Kind::all);
    measure ("SPACE, all layers", 3);
    e->spaceControlsForTests (false).select (gssui::SpaceSelection::Kind::layer, 2);
    measure ("SPACE, a layer", 3);
    e->showPage (4);
    // Classic: the whole sound's one cloud
    setParameter (p, "layerMode", 1.0f);
    for (int i = 0; i < 200 && p.getStatus().busy; ++i)
        pump (0.05);
    pump (0.5);
    e->showPage (3);
    setParameter (p, "wholeMotion", 1.0f);
    setParameter (p, "wholeMotionAmount", 80.0f);
    setParameter (p, "wholeSpread", 30.0f);
    play.run (1, { { 0, off (57) } });
    play.run (1, { { 0, on (57) } });
    pump (1.4);
    shot ("classic");
    e->showPage (4);
    e->spaceControlsForTests (true).select (gssui::SpaceSelection::Kind::whole);
    pump (0.8);
    shot ("classic_fx");
    play.run (1, { { 0, off (57) } });
    setParameter (p, "layerMode", 0.0f);
    // (2026-11-10) sixteen layers: the chips narrow, the matrix's columns close, the lists in two columns
    setParameter (p, "layers", 16.0f);
    for (int i = 0; i < 200 && p.getStatus().busy; ++i)
        pump (0.05);
    pump (0.5);
    for (const char* id : { "layer9StretchOn", "layer11PrismOn", "layer12ZipOn", "layer14DisperseOn", "layer16ExciteOn", "layer16RatchetOn", "layer10Mute", "layer13Solo" })
        setParameter (p, id, 1.0f);
    for (int k = 8; k < 16; ++k)
    {
        const juce::String id = "layer" + juce::String (k + 1);
        setParameter (p, (id + "Pan").toRawUTF8(), static_cast<float> (-70 + (k - 8) * 20));
        setParameter (p, (id + "Distance").toRawUTF8(), static_cast<float> (20 + ((k * 37) % 70)));
        setParameter (p, (id + "Motion").toRawUTF8(), static_cast<float> (k % 5));
    }
    setParameter (p, "layer13Solo", 0.0f);
    e->showPage (3);
    space.select (gssui::SpaceSelection::Kind::all);
    play.run (1, { { 0, on (57) } });
    pump (1.6);
    shot ("space_all_16");
    space.select (gssui::SpaceSelection::Kind::layer, 15);
    pump (0.8);
    shot ("space_layer_16");
    e->showPage (4);
    fx.select (gssui::SpaceSelection::Kind::all);
    pump (0.8);
    shot ("fx_all_16");
    fx.select (gssui::SpaceSelection::Kind::well);
    pump (0.8);
    shot ("fx_well_16");
    fx.select (gssui::SpaceSelection::Kind::layer, 15);
    pump (0.8);
    shot ("fx_layer_16");
    play.run (1, { { 0, off (57) } });
    window.clearContentComponent();
}

// The layers shown (2026-11-07, docs/art/layer_states.html): splitting the sound into another
// count says so while it works, then the overview has that many; the rails' strip lies between
// the note names and the spectrum (the plot moved right by it), one rail per layer, dark to
// bright left to right, each found under the mouse over its own range, none over the spectrum.
void testLayerRails()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    const int builds = p.getStatus().builds;
    setParameter (p, "layers", 4.0f);
    juce::String seen;
    Player idle { p, {}, {} };
    for (int i = 0; i < 20000 && seen.isEmpty(); ++i)
    {
        const auto s = p.getStatus();
        if (s.busyA)
            seen = s.text;
        else if (s.builds > builds)
            break;
        idle.run (1);
        std::this_thread::sleep_for (std::chrono::microseconds (300));
    }
    CHECK (waitForBuilds (p, builds + 1));
    const auto overview = p.getOverview (GssAudioProcessor::slotA);
    std::printf ("  layer rails: while split: '%s'; then %d layers\n", seen.toRawUTF8(), overview != nullptr ? overview->layers : -1);
    CHECK (seen.contains ("Splitting") && seen.contains ("into 4 layers"));
    CHECK (overview != nullptr && overview->layers == 4);
    // The same count again with another seed: "again".
    const int builds2 = p.getStatus().builds;
    p.splitAgain();
    seen = {};
    for (int i = 0; i < 20000 && seen.isEmpty(); ++i)
    {
        const auto s = p.getStatus();
        if (s.busyA)
            seen = s.text;
        else if (s.builds > builds2)
            break;
        idle.run (1);
        std::this_thread::sleep_for (std::chrono::microseconds (300));
    }
    CHECK (waitForBuilds (p, builds2 + 1));
    std::printf ("  layer rails: split again: '%s'\n", seen.toRawUTF8());
    CHECK (seen.contains ("Splitting") && seen.contains ("again"));

    // The strip, the rails' places, what the mouse finds.
    CHECK (std::abs (gsslayout::plotOf ({ 0.0f, 0.0f, 1000.0f, 500.0f }).getX() - (46.0f + gsslayout::railWidth)) < 1.0e-4f);
    bool ordered = true, inside = true;
    for (const int n : { 2, 4, 6, 8, 16 })
        for (int k = 0; k < n; ++k)
        {
            const float x = gsslayout::railX (k, n);
            inside = inside && x > -gsslayout::railWidth && x < -2.0f;
            ordered = ordered && (k == 0 || x > gsslayout::railX (k - 1, n));
        }
    CHECK (ordered && inside);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    e->refreshNow();
    auto& view = e->sampleView();
    view.setGpu (true);  // (the rails are the GPU view's)
    const auto plot = view.gpuPlot();
    int found = 0;
    for (int k = 0; k < overview->layers; ++k)
    {
        const float mid = 0.5f * (overview->layerLowNote[static_cast<std::size_t> (k)] + overview->layerHighNote[static_cast<std::size_t> (k)]);
        const juce::Point<float> at { plot.getX() + gsslayout::railX (k, overview->layers), plot.getY() + plot.getHeight() * (1.0f - gssvis::noteToY (mid)) };
        found += view.layerAt (at) == k ? 1 : 0;
    }
    const bool none = view.layerAt (plot.getCentre()) < 0 && view.layerAt ({ plot.getX() - gsslayout::railWidth - 10.0f, plot.getCentreY() }) < 0;
    std::printf ("  layer rails: %d of %d found under the mouse at their own places, none over the spectrum or the note names: %s\n", found,
                 overview->layers, none ? "yes" : "NO");
    CHECK (found == overview->layers && none);
    view.setGpu (false);
}

// Classic says how it splits the sound (2026-11-07, docs/art/classic_bands.html): the window's
// title and its strip's bands under the mouse, the layers' header (its count and Split again
// dimmed), as Shape sets them; Modern as before. And Velocity: the level's depth only (the
// filter follows the keys by itself).
void testClassicView()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    auto& view = e->sampleView();
    e->refreshNow();
    const juce::String modernTitle = view.splitText(), modernHeader = e->layersHeaderForTests();
    setParameter (p, "layerMode", 1.0f);
    setParameter (p, "shape", 0.5f);
    e->refreshNow();
    const auto overview = p.getOverview (GssAudioProcessor::slotA);
    const auto expected = gss::classicBands (0.5f, overview != nullptr ? overview->sampleRate : rate);
    const juce::String title = view.splitText(), header = e->layersHeaderForTests();
    view.setGpu (true);
    const auto plot = view.gpuPlot();
    int found = 0, tried = 0;
    for (int i = 0; i < expected.count; ++i)
    {
        const auto note = static_cast<float> (69.0 + 12.0 * std::log2 (expected.centreHz (i) / 440.0));
        if (note < gssvis::noteBottom || note > gssvis::noteTop)
            continue;
        ++tried;
        const juce::Point<float> at { plot.getX() - 0.5f * gsslayout::railWidth, plot.getY() + plot.getHeight() * (1.0f - gssvis::noteToY (note)) };
        found += view.bandAt (at) == i && view.layerAt (at) < 0 ? 1 : 0;
    }
    const bool noneElsewhere = view.bandAt (plot.getCentre()) < 0;
    view.setGpu (false);
    setParameter (p, "shape", 0.0f);
    e->refreshNow();
    const juce::String whole = view.splitText();
    setParameter (p, "layerMode", 0.0f);
    e->refreshNow();
    const juce::String backTitle = view.splitText(), backHeader = e->layersHeaderForTests();
    std::printf ("  classic view: Modern '%s' / '%s'; Classic '%s' / '%s'; %d of %d bands found at their rungs; shape 0 '%s'; back '%s' / '%s'\n",
                 modernTitle.toRawUTF8(), modernHeader.toRawUTF8(), title.toRawUTF8(), header.toRawUTF8(), found, tried, whole.toRawUTF8(),
                 backTitle.toRawUTF8(), backHeader.toRawUTF8());
    CHECK (modernTitle.endsWith (" layers") && modernHeader.isEmpty() && backTitle == modernTitle && backHeader.isEmpty());
    CHECK (title.contains (juce::String (expected.count) + juce::String (juce::CharPointer_UTF8 (" bands \xc2\xb7 11 semitones each"))));
    CHECK (header.contains ("Shape sets it") && header.contains (juce::String (expected.count)) && header.endsWith ("dimmed"));
    CHECK (tried >= 5 && found == tried && noneElsewhere);
    CHECK (whole.contains ("1 band: the whole sound"));
    editor.reset();

    // Velocity: a note at 64 against one at 127, at depth 1 and at 0 (the level's alone).
    const auto played = [&] (float depth, float velocity) {
        GssAudioProcessor q;
        prepare (q, rate);
        q.loadSampleForTests (testSample (rate), rate, "partials");
        CHECK (waitForBuilds (q, 1));
        setParameter (q, "fixedSeed", 1.0f);
        setParameter (q, "loudnessAlign", 0.0f);
        setParameter (q, "velocityDepth", depth);
        Player player { q, {}, {} };
        player.run (120, { { 0, on (60, velocity) } });
        return player.rmsDb (static_cast<std::size_t> (0.3 * rate), player.left.size());
    };
    const double loud1 = played (1.0f, 1.0f), soft1 = played (1.0f, 64.0f / 127.0f), loud0 = played (0.0f, 1.0f), soft0 = played (0.0f, 64.0f / 127.0f);
    std::printf ("  classic view: velocity 64 against 127: %+.2f dB at depth 1, %+.2f dB at depth 0\n", soft1 - loud1, soft0 - loud0);
    CHECK (std::abs (soft1 - loud1 - 20.0 * std::log10 (64.0 / 127.0)) < 0.5 && std::abs (soft0 - loud0) < 0.5);
}

// GPU, by name only (it opens a window): A and B loaded, the A/B mix at 20 % and at 80 %, the
// editor as the window shows it saved (gss_gpu_ab20.png, gss_gpu_ab80.png in the temp folder).
void testGpuAB()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    p.loadSampleForTests (testSample (rate), rate, "partials B", GssAudioProcessor::slotB);
    CHECK (waitForBuilds (p, 1) && p.hasSample (GssAudioProcessor::slotB));
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    if (e == nullptr)
        return;
    juce::DocumentWindow window ("gss A/B test", juce::Colours::black, 0);
    window.setUsingNativeTitleBar (true);
    window.setContentNonOwned (editor.get(), true);
    window.setVisible (true);
    Player play { p, {}, {} };
    const auto pump = [&] (double seconds) {
        const double until = juce::Time::getMillisecondCounterHiRes() + seconds * 1000.0;
        while (juce::Time::getMillisecondCounterHiRes() < until)
        {
            play.run (1);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (4);
        }
    };
    play.run (1, { { 0, on (57) } });
    pump (2.0);
    if (! e->gpuViewActive())
    {
        std::printf ("  GPU A/B: no GPU here: skipped\n");
        window.clearContentComponent();
        return;
    }
    for (const float mix : { 20.0f, 80.0f, 50.0f })
    {
        if (mix == 50.0f)
        {
            // The tracks: A stretched to half again its length, B moved 1.5 s on and trimmed to 0.5..3 s.
            p.setClip (GssAudioProcessor::slotA, { 0.0, 6.0, 0.0, -1.0, false });
            p.setClip (GssAudioProcessor::slotB, { 1.5, 2.5, 0.5, 3.0, false });
            play.run (1, { { 0, off (57) } });
            play.run (1, { { 0, on (57) } });
        }
        setParameter (p, "mixB", mix);
        pump (1.0);
        e->requestGpuSnapshot();
        juce::Image shot;
        for (int i = 0; i < 100 && ! e->takeGpuSnapshot (shot); ++i)
            pump (0.02);
        if (! shot.isValid())
            continue;
        const float scale = static_cast<float> (shot.getWidth()) / static_cast<float> (std::max (1, editor->getWidth()));
        const auto ui = editor->createComponentSnapshot (editor->getLocalBounds(), true, scale);
        juce::Image full (juce::Image::ARGB, shot.getWidth(), shot.getHeight(), true, juce::SoftwareImageType());
        {
            juce::Graphics g (full);
            g.drawImageAt (shot.convertedToFormat (juce::Image::ARGB), 0, 0);
            g.drawImageAt (ui.convertedToFormat (juce::Image::ARGB), 0, 0);
        }
        const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_gpu_ab" + juce::String (juce::roundToInt (mix)) + ".png");
        file.deleteFile();
        juce::FileOutputStream stream (file);
        juce::PNGImageFormat().writeImageToStream (full, stream);
        std::printf ("  GPU A/B: mix %.0f %% saved %s\n", static_cast<double> (mix), file.getFullPathName().toRawUTF8());
        if (mix == 50.0f && ! p.hasSample (2))
        {
            // (step 2: a second sample on A from 4.5 s, over A's end)
            p.loadSampleForTests (testSample (rate), rate, "partials 2", 2, 4.5);
            for (int i = 0; i < 300 && p.getOverview (2) == nullptr; ++i)
                pump (0.05);
            pump (1.0);
            e->requestGpuSnapshot();
            juce::Image two;
            for (int i = 0; i < 100 && ! e->takeGpuSnapshot (two); ++i)
                pump (0.02);
            if (two.isValid())
            {
                const auto ui2 = editor->createComponentSnapshot (editor->getLocalBounds(), true, scale);
                juce::Image both (juce::Image::ARGB, two.getWidth(), two.getHeight(), true, juce::SoftwareImageType());
                {
                    juce::Graphics g (both);
                    g.drawImageAt (two.convertedToFormat (juce::Image::ARGB), 0, 0);
                    g.drawImageAt (ui2.convertedToFormat (juce::Image::ARGB), 0, 0);
                }
                const auto out = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_gpu_pieces.png");
                out.deleteFile();
                juce::FileOutputStream s2 (out);
                juce::PNGImageFormat().writeImageToStream (both, s2);
                std::printf ("  GPU A/B: two samples on A saved %s\n", out.getFullPathName().toRawUTF8());
            }
        }
    }
    window.clearContentComponent();
}

// Loop (2026-11-21, the user: "the playhead stops when it reaches the end; I want it to loop"): a
// switch under the playhead's mode, on unless switched off (a project from before has no word of it:
// on); a held note is heard on past the timeline's end, off it ends there; the engine gets it; in
// Hold the switch is dimmed.
void testLoopSwitch()
{
    const double rate = 48000.0;
    // A note from 3 s of a sample 4 s long, held 3 s: its level over its last second (dB), and over its first half.
    const auto played = [&] (int loop, double& first) {
        GssAudioProcessor p;
        p.setNonRealtime (true);
        prepare (p, rate);
        p.loadSampleForTests (testSample (rate), rate, "partials");
        CHECK (waitForBuilds (p, 1));
        setParameter (p, "shape", 0.0f);
        setParameter (p, "position", 75.0f);
        if (loop >= 0)
            setParameter (p, "loop", static_cast<float> (loop));
        Player player { p, {}, {} };
        player.run (static_cast<int> (3.0 * rate) / block, { { 0, juce::MidiMessage::noteOn (1, 60, 1.0f) } });
        first = player.rmsDb (static_cast<std::size_t> (0.3 * rate), static_cast<std::size_t> (0.8 * rate));
        return player.rmsDb (static_cast<std::size_t> (2.0 * rate), static_cast<std::size_t> (3.0 * rate));
    };
    double firstAsIs = 0.0, firstOn = 0.0, firstOff = 0.0;
    const double asIs = played (-1, firstAsIs), on = played (1, firstOn), off = played (0, firstOff);
    std::printf ("  the loop switch: a note held past the timeline's end, its last second against its first half: as a new instance is %+.1f dB, on %+.1f dB, off %+.1f dB\n",
                 asIs - firstAsIs, on - firstOn, off - firstOff);
    CHECK (std::abs (asIs - firstAsIs) < 4.0 && std::abs (on - firstOn) < 4.0 && off - firstOff < -40.0);

    GssAudioProcessor p;
    prepare (p, rate);
    auto* parameter = p.getState().getParameter ("loop");
    CHECK (parameter != nullptr);
    if (parameter == nullptr)
        return;
    CHECK (parameter->getValue() > 0.5f && parameter->getName (40) == "Loop");
    // A project from before: no word of it; one saved with it off: off.
    setParameter (p, "loop", 0.0f);
    juce::MemoryBlock kept;
    p.getStateInformation (kept);
    {
        GssAudioProcessor q;
        prepare (q, rate);
        q.setStateInformation (kept.getData(), static_cast<int> (kept.getSize()));
        CHECK (q.getState().getParameter ("loop")->getValue() < 0.5f);
    }
    {
        auto tree = p.getState().copyState();
        for (int i = tree.getNumChildren(); --i >= 0;)
            if (tree.getChild (i).getProperty ("id").toString() == "loop")
                tree.removeChild (i, nullptr);
        GssAudioProcessor q;
        prepare (q, rate);
        setParameter (q, "loop", 0.0f);
        q.getState().replaceState (tree);
        CHECK (q.getState().getParameter ("loop")->getValue() > 0.5f);
    }
    // In the editor: MAIN's, under Free run; dimmed in Hold.
    setParameter (p, "loop", 1.0f);
    p.setEditorMode (0);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    const auto find = [&] (const juce::String& id) -> juce::Component* {
        juce::Component* found = nullptr;
        const std::function<void (juce::Component&)> walk = [&] (juce::Component& c) {
            for (auto* child : c.getChildren())
            {
                if (found == nullptr && child->getComponentID() == id)
                    found = child;
                walk (*child);
            }
        };
        walk (*editor);
        return found;
    };
    e->showPage (0);
    for (int i = 0; i < 14; ++i)
        e->refreshNow();
    auto* key = dynamic_cast<juce::ToggleButton*> (find ("loop"));
    auto* freeRun = find ("runFree");
    CHECK (key != nullptr && freeRun != nullptr);
    if (key == nullptr || freeRun == nullptr)
        return;
    CHECK (key->isShowing() == freeRun->isShowing() && key->getToggleState() && key->isEnabled() && key->getButtonText() == "Loop");
    // (2026-11-26, docs/art/harmony_main.html: Loop beside On hits under the playhead's knobs, not in the modes' column)
    auto* hits = find ("positionHits");
    CHECK (hits != nullptr && key->getY() == hits->getY() && key->getX() > hits->getRight() && key->getRight() < freeRun->getX()
           && ! key->getBounds().intersects (freeRun->getBounds()));
    if (auto* body = key->getParentComponent())
        CHECK (body->getLocalBounds().contains (key->getBounds()));
    setParameter (p, "playheadMode", 2.0f);
    for (int i = 0; i < 4; ++i)
        e->refreshNow();
    CHECK (! key->isEnabled());
    setParameter (p, "playheadMode", 0.0f);
    for (int i = 0; i < 4; ++i)
        e->refreshNow();
    CHECK (key->isEnabled());
}

// What a route moves is seen moving (2026-11-21, the user: "a parameter an LFO or an envelope is
// linked to should be seen moving; the others may all do, the A/B mix does not: check them all").
// Every target a route can move has, on some page, a control that shows how far the routes take it
// and where it stands now (a knob: outside its ring; a line: under it; the A / B fader: beside its
// travel), none one that only says it is moved. The A / B mix: its mark goes down its travel as the
// mod wheel takes it towards B, and is drawn there.
void testMovedControlsMove()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    p.loadSampleForTests (testSample (rate), rate, "partials B", GssAudioProcessor::slotB);
    CHECK (waitForBuilds (p, 1));
    p.setEditorMode (0);
    // Each target: the ways it is shown (bit 0 a ring, 1 a line, 2 the fader, 3 a mark only), over
    // the pages, the folds open and shut, Modern and Classic, every curve's tab.
    std::array<int, gssmod::numTargets> ways {};
    for (int mode = 0; mode < 2; ++mode)
        for (const int folds : { 0x7f, 0x7f & ~1, 0x7f & ~2, 0x7f & ~3, 0x10 })  // (2026-11-30: VOICE alone open: its filter and width)
        {
            setParameter (p, "layerMode", static_cast<float> (mode));
            p.setEditorFolds (folds);
            std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
            auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
            CHECK (e != nullptr);
            if (e == nullptr)
                return;
            for (int page = 0; page < 5; ++page)
                for (int curve = 0; curve < (page == 0 && mode == 1 ? 6 : 1); ++curve)
                {
                    e->showPage (page);
                    e->showCurveForTests (curve);
                    for (int i = 0; i < 20; ++i)
                        e->refreshNow();
                    for (const auto& [target, kind] : e->routeAnchorKindsForTests())
                        ways[static_cast<std::size_t> (target)] |= 1 << std::clamp (kind, 0, 3);
                }
        }
    int nowhere = 0, markOnly = 0, rings = 0, lines = 0, faders = 0;
    for (int t = 0; t < gssmod::numTargets; ++t)
    {
        const int w = ways[static_cast<std::size_t> (t)];
        nowhere += w == 0;
        markOnly += (w & 8) != 0;
        rings += (w & 1) != 0;
        lines += (w & 2) != 0;
        faders += (w & 4) != 0;
        if (w == 0 || (w & 8) != 0)
            std::printf ("  a moved control: %s %s\n", gssmod::targetName (t), w == 0 ? "is shown nowhere" : "wears a mark that stands still");
    }
    std::printf ("  what a route moves: %d targets; shown by a knob's ring %d, under a line %d, beside the fader %d; nowhere %d, by a still mark %d\n",
                 gssmod::numTargets, rings, lines, faders, nowhere, markOnly);
    CHECK (nowhere == 0 && markOnly == 0 && ways[static_cast<std::size_t> (gssmod::mixB)] == 4);

    // The A / B mix at 50 %, the mod wheel taking it 30 % of its range towards B.
    setParameter (p, "layerMode", 0.0f);
    setParameter (p, "mixB", 50.0f);
    const int wheel = static_cast<int> (gssmod::Source::modWheel);
    CHECK (p.addRoute (wheel, gssmod::mixB, 0.3f) >= 0);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    Player player { p, {}, {} };
    const auto settle = [&] {
        for (int i = 0; i < 14; ++i)
            e->refreshNow();
    };
    e->showRangeGripsForTests (false);  // (2026-11-28: the range's handles sit where the mark stands at the wheel's two ends)
    const auto lit = [&] (juce::Point<float> at) {
        // (how bright the editor is drawn about a point: the mark's own few pixels)
        const auto shot = editor->createComponentSnapshot (juce::Rectangle<int> (juce::roundToInt (at.x) - 2, juce::roundToInt (at.y) - 2, 4, 4), true, 1.0f);
        float sum = 0.0f;
        for (int y = 0; y < shot.getHeight(); ++y)
            for (int x = 0; x < shot.getWidth(); ++x)
                sum += shot.getPixelAt (x, y).getBrightness();
        return sum / static_cast<float> (std::max (1, shot.getWidth() * shot.getHeight()));
    };
    for (const int page : { 0, 1, 2 })
    {
        e->showPage (page);
        player.run (2, { { 0, juce::MidiMessage::controllerEvent (1, 1, 0) } });
        settle();
        const auto fader = e->mixFaderBoundsForTests().toFloat();
        const float top = fader.getY() + 24.0f, travel = fader.getHeight() - 48.0f;
        const auto down = e->routeMarkForTests (gssmod::mixB);
        const auto wornDown = e->routeShownForTests (gssmod::mixB);
        const float litDownAtDown = lit (down);
        player.run (2, { { 0, juce::MidiMessage::controllerEvent (1, 1, 127) } });
        settle();
        const auto up = e->routeMarkForTests (gssmod::mixB);
        const auto wornUp = e->routeShownForTests (gssmod::mixB);
        const float litUpAtUp = lit (up), litUpAtDown = lit (down);
        player.run (2, { { 0, juce::MidiMessage::controllerEvent (1, 1, 0) } });
        settle();
        const float litDownAtUp = lit (up);
        if (page == 0)
            std::printf ("  the A / B mix moved by the wheel: worn %.2f .. %.2f; the wheel down now %.2f, its mark at y %.1f (the travel %.1f .. %.1f); up now %.2f, at y %.1f; "
                         "drawn there %.2f against %.2f, and %.2f against %.2f\n",
                         wornDown[0], wornDown[1], wornDown[2], down.y, top, top + travel, wornUp[2], up.y, litUpAtUp, litDownAtUp, litDownAtDown, litUpAtDown);
        CHECK (std::abs (wornDown[0] - 0.5f) < 0.01f && std::abs (wornDown[1] - 0.8f) < 0.01f && std::abs (wornDown[2] - 0.5f) < 0.01f && std::abs (wornUp[2] - 0.8f) < 0.01f);
        CHECK (travel > 20.0f && std::abs (down.y - (top + 0.5f * travel)) < 1.0f && std::abs (up.y - (top + 0.8f * travel)) < 1.0f);
        CHECK (down.x == up.x && down.x > fader.getX() && down.x < fader.getCentreX() - 9.0f);
        // (drawn: brighter where it stands than the same place once it has gone)
        CHECK (litUpAtUp > litDownAtUp + 0.15f && litDownAtDown > litUpAtDown + 0.15f);
    }
    // Off: nothing worn.
    p.setRouteOn (p.routeFor (wheel, gssmod::mixB), false);
    settle();
    CHECK (e->routeShownForTests (gssmod::mixB)[0] < 0.0f && e->routeMarkForTests (gssmod::mixB).x < 0.0f);
}

// The tracks in the editor (2026-11-07): B's clip dragged by its header moves it on the timeline
// (as far as the mouse went, at the timeline's scale), its right edge stretches it (reading
// slower), with Alt trims it (as fast, less of the sample), a double click on its header puts it
// back at the start at its own length; a press elsewhere still plays there.
void testTrackDrags()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    p.loadSampleForTests (testSample (rate), rate, "partials B", GssAudioProcessor::slotB);
    CHECK (waitForBuilds (p, 1) && p.hasSample (GssAudioProcessor::slotB));
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    if (e == nullptr)
        return;
    e->refreshNow();
    auto& view = e->sampleViewOf (GssAudioProcessor::slotB);
    view.setGpu (true);
    e->refreshNow();
    auto source = juce::Desktop::getInstance().getMainMouseSource();
    const auto event = [&] (juce::Point<float> at, juce::Point<float> down, juce::ModifierKeys mods, int clicks = 1) {
        return juce::MouseEvent (source, at, mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view, juce::Time::getCurrentTime(), down,
                                 juce::Time::getCurrentTime(), clicks, at != down);
    };
    const auto left = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier);
    const auto drag = [&] (juce::Point<float> from, float dx, juce::ModifierKeys mods) {
        view.mouseDown (event (from, from, mods));
        view.mouseDrag (event (from.translated (dx, 0.0f), from, mods));
        view.mouseUp (event (from.translated (dx, 0.0f), from, mods.withoutMouseButtons()));
        e->refreshNow();
    };
    const auto plot = view.gpuPlot();
    const double timeline = view.track().timeline, perPx = timeline / plot.getWidth();
    auto clip = view.clipArea (0);
    // Move by its header 100 px.
    drag ({ clip.getCentreX(), clip.getY() + 8.0f }, 100.0f, left);
    const auto moved = p.getClip (GssAudioProcessor::slotB);
    // Stretch its right edge 50 px (the timeline as it is now).
    clip = view.clipArea (0);
    const double perPx2 = view.track().timeline / plot.getWidth();
    drag ({ clip.getRight() - 1.0f, clip.getCentreY() }, 50.0f, left);
    const auto stretched = p.getClip (GssAudioProcessor::slotB);
    // Trim its right edge back 80 px with Alt.
    clip = view.clipArea (0);
    const double perPx3 = view.track().timeline / plot.getWidth();
    drag ({ clip.getRight() - 1.0f, clip.getCentreY() }, -80.0f, left.withFlags (juce::ModifierKeys::altModifier));
    const auto trimmed = p.getClip (GssAudioProcessor::slotB);
    std::printf ("  track drags: moved to %.3f s (%.3f expected), stretched to %.3f s, trimmed to %.3f s reading to %.3f s\n", moved.start, 100.0 * perPx,
                 stretched.length, trimmed.length, trimmed.to);
    CHECK (std::abs (moved.start - 100.0 * perPx) < 1e-6 && ! moved.followA);
    CHECK (std::abs (stretched.length - (4.0 + 50.0 * perPx2)) < 1e-6 && std::abs (stretched.start - moved.start) < 1e-9);
    const double speed = (stretched.to - stretched.from) / stretched.length;
    CHECK (std::abs (trimmed.to - (stretched.to - 80.0 * perPx3 * speed)) < 1e-6 && std::abs ((trimmed.to - trimmed.from) / trimmed.length - speed) < 1e-9);
    // A double click on its header: back to the start, its own length.
    clip = view.clipArea (0);
    const juce::Point<float> header { clip.getCentreX(), clip.getY() + 8.0f };
    view.mouseDoubleClick (event (header, header, left, 2));
    const auto reset = p.getClip (GssAudioProcessor::slotB);
    CHECK (reset == gss::Clip {});
    juce::ignoreUnused (perPx);

    // (2026-11-21) An edge trimmed snaps as one stretched does: to the timeline's start and to the
    // other clips' ends, within 6 px; as fast as before. A clip from 1 s to 5 s reading 1.5 .. 5.5 s
    // of a sample 6 s long; another clip's ends at 3 s and 7 s; a pixel 0.01 s.
    {
        gssui::SampleView::Track t;
        t.timeline = 10.0;
        t.pieces[0].has = true;
        t.pieces[0].place = { 1.0, 5.0, 1.0, 0.5, true };
        t.pieces[0].seconds = 6.0;
        t.edges[0] = 3.0;
        t.edges[1] = 7.0;
        t.numEdges = 2;
        const juce::Rectangle<float> area (0.0f, 0.0f, 1000.0f, 40.0f);
        using Grab = gssui::ClipGrab;
        // Its end (held at 5 s) to 3.03 s: at 3 s; to 3.20 s: there.
        const auto endNear = gssui::draggedClip (t, 0, Grab::right, true, 10.0, area, 5.0, 303.0f);
        const auto endFar = gssui::draggedClip (t, 0, Grab::right, true, 10.0, area, 5.0, 320.0f);
        CHECK (std::abs (endNear.start + endNear.length - 3.0) < 1e-9 && std::abs (endNear.to - 3.5) < 1e-9 && std::abs (endNear.from - 1.5) < 1e-9);
        CHECK (std::abs (endFar.start + endFar.length - 3.2) < 1e-6);
        // Its start (held at 1 s) to 2.97 s: at 3 s; to 0.04 s: at the timeline's start.
        const auto startNear = gssui::draggedClip (t, 0, Grab::left, true, 10.0, area, 1.0, 297.0f);
        const auto startZero = gssui::draggedClip (t, 0, Grab::left, true, 10.0, area, 1.0, 4.0f);
        CHECK (std::abs (startNear.start - 3.0) < 1e-9 && std::abs (startNear.from - 3.5) < 1e-9 && std::abs (startNear.start + startNear.length - 5.0) < 1e-9);
        CHECK (std::abs (startZero.start) < 1e-9 && std::abs (startZero.from - 0.5) < 1e-9);
        // Reading twice as fast: the edge still where it snaps, the sample's second that is there.
        t.pieces[0].place = { 1.0, 5.0, 2.0, -1.0, true };   // (1 .. 9 s of a sample 10 s long)
        t.pieces[0].seconds = 10.0;
        const auto fast = gssui::draggedClip (t, 0, Grab::right, true, 10.0, area, 5.0, 296.0f);
        CHECK (std::abs (fast.start + fast.length - 3.0) < 1e-9 && std::abs (fast.to - 5.0) < 1e-9);
        // Where the sample runs out before the place it would snap to: at its end.
        const auto out = gssui::draggedClip (t, 0, Grab::right, true, 10.0, area, 5.0, 702.0f);
        CHECK (std::abs (out.to - 10.0) < 1e-9 && std::abs (out.start + out.length - 5.5) < 1e-9);
        std::printf ("  a trimmed edge: its end let go at 3.03 s stands at %.3f s (reading to %.3f s), at 3.20 s at %.3f s; its start at 2.97 s at %.3f s, at 0.04 s at %.3f s\n",
                     endNear.start + endNear.length, endNear.to, endFar.start + endFar.length, startNear.start, startZero.start);
    }
}

// The grains on the tracks' strips (2026-11-21, the user: "with only the time strips at the top I
// want a brief animation of how the particles move, as the first demo had"; the sample
// docs/art/strip_grains.html, its first variant, the five points "all as you propose"): a row a
// layer down the strip, each layer's playhead a tick in its row (its spray a faint band), a grain a
// bead where it reads now (in its layer's colour, on its own track's strip), a tile a short dash,
// an attack a line through the strip that flashes; the waveform dimmer while it sounds; on both
// strips whatever else is shown, on VOICE and MOD and in the simple mode as on MAIN. Drawn in
// software for the machines that are not fast: so many at most on a strip, the rest left out in
// proportion (the attacks all kept), nothing drawn again once nothing moves.
void testStripGrains()
{
    using Kind = gss::Particle::Kind;
    const double rate = 48000.0;
    const auto brightness = [] (const juce::Image& image, float x, float y) {
        return image.getPixelAt (static_cast<int> (std::floor (x)), static_cast<int> (std::floor (y))).getPerceivedBrightness();  // (the pixel the point is in)
    };
    const auto overviewOf = [] (int layers, double seconds) {
        auto o = std::make_shared<GssAudioProcessor::Overview>();
        o->seconds = seconds;
        o->layers = layers;
        o->waveMax.assign (256, 0.6f);
        o->waveMin.assign (256, -0.6f);
        return o;
    };
    const auto trackOf = [&] (std::shared_ptr<const GssAudioProcessor::Overview> o, gss::ClipPlace place, double timeline) {
        gssui::SampleView::Track t;
        t.timeline = timeline;
        t.pieces[0].has = true;
        t.pieces[0].place = place;
        t.pieces[0].seconds = o->seconds;
        t.pieces[0].name = "tone";
        t.pieces[0].overview = std::move (o);
        return t;
    };
    const double t0 = 100.0;
    const auto particle = [&] (Kind kind, int slot, int layer, double source, double span, double length, bool backwards = false, float gain = 1.0f) {
        gss::Particle p;
        p.kind = kind;
        p.slot = static_cast<std::uint8_t> (slot);
        p.layer = static_cast<std::int8_t> (layer);
        p.sourceSec = static_cast<float> (source);
        p.spanSec = static_cast<float> (span);
        p.lengthSec = static_cast<float> (length);
        p.backwards = backwards;
        p.gain = gain;
        p.stamp = t0;
        return p;
    };
    // A strip by itself: 834 x 66, a timeline of 4 s, a sample of 6 layers over all of it.
    {
        gssui::TrackStrip strip (0);
        strip.setVisible (true);  // (by itself, in no window)
        strip.setBounds (0, 0, 834, 66);
        strip.setTrack (trackOf (overviewOf (6, 4.0), { 0.0, 4.0, 1.0, 0.0, true }, 4.0));
        CHECK (strip.rowsShown() == 6 && strip.grainsShown() == 0 && ! strip.advance (t0));
        const auto first = strip.rowArea (0), third = strip.rowArea (2), last = strip.rowArea (5);
        CHECK (first.getY() >= 3.0f && first.getBottom() <= third.getY() + 0.01f && third.getBottom() <= last.getY() + 0.01f && last.getBottom() <= 63.0f
               && std::abs (first.getHeight() - last.getHeight()) < 0.01f);
        // A grain of layer 3 reading 1.0 .. 1.4 s over 0.4 s: a bead in its row, where it reads now.
        auto g = particle (Kind::grain, 0, 2, 1.0, 0.4, 0.4);
        strip.addGrains (&g, 1, t0);
        CHECK (strip.grainsShown() == 1 && strip.advance (t0 + 0.1));
        const auto early = strip.grainShown (0, t0 + 0.1), late = strip.grainShown (0, t0 + 0.3);
        std::printf ("  the strips' grains: one of layer 3 reading 1.0 .. 1.4 s: 0.1 s in at %.1f px (1.1 s is at %.1f), 0.3 s in at %.1f px (1.3 s at %.1f); y %.1f in its row %.1f .. %.1f\n",
                     early.at.x, strip.xOfTimeline (1.1), late.at.x, strip.xOfTimeline (1.3), early.at.y, third.getY(), third.getBottom());
        CHECK (early.kind == Kind::grain && early.layer == 2 && std::abs (early.at.x - strip.xOfTimeline (1.1)) < 0.5f && std::abs (late.at.x - strip.xOfTimeline (1.3)) < 0.5f);
        CHECK (early.at.y >= third.getY() - 0.01f && early.at.y <= third.getBottom() + 0.01f && early.level > 0.3f && early.level <= 1.0f);
        // Drawn: a bright bead there, none a little to its left; brighter than the waveform under it.
        {
            strip.advance (t0 + 0.2);
            const auto middle = strip.grainShown (0, t0 + 0.2);
            const auto shot = strip.createComponentSnapshot (strip.getLocalBounds(), true, 1.0f);
            const float on = brightness (shot, middle.at.x, middle.at.y), beside = brightness (shot, middle.at.x - 14.0f, middle.at.y);
            std::printf ("    drawn: %.2f at the bead, %.2f beside it\n", on, beside);
            CHECK (on > 0.7f && on > beside + 0.25f);
        }
        // Over once it has sounded; a strip with nothing on it moves nothing.
        for (int i = 0; i < 120; ++i)
            strip.advance (t0 + 0.5 + i / 60.0);
        CHECK (strip.grainsShown() == 0 && ! strip.advance (t0 + 3.0) && strip.waveDim() < 0.01f);
        // One read backwards goes the other way.
        auto back = particle (Kind::grain, 0, 0, 2.0, 0.4, 0.4, true);
        strip.addGrains (&back, 1, t0);
        CHECK (strip.grainsShown() == 1 && strip.grainShown (0, t0 + 0.1).at.x > strip.grainShown (0, t0 + 0.3).at.x
               && std::abs (strip.grainShown (0, t0 + 0.1).at.x - strip.xOfTimeline (2.3)) < 0.5f);
        // Not this strip's, or nothing to show: the other track's, a sample not on the track, a layer
        // the sample has not, a silent one, one over before it came, one read outside its clip.
        const gss::Particle none[] { particle (Kind::grain, 1, 0, 1.0, 0.1, 0.4), particle (Kind::grain, 2, 0, 1.0, 0.1, 0.4), particle (Kind::grain, 0, 6, 1.0, 0.1, 0.4),
                                     particle (Kind::grain, 0, 0, 1.0, 0.1, 0.4, false, 0.0f), particle (Kind::grain, 0, 0, 5.5, 0.1, 0.4) };
        strip.addGrains (none, 5, t0);
        auto old = particle (Kind::grain, 0, 0, 1.0, 0.1, 0.4);
        old.stamp = t0 - 2.0;
        strip.addGrains (&old, 1, t0);
        CHECK (strip.grainsShown() == 1);
    }
    // A clip from 1 s reading its sample twice as fast from its second 0.5 on (2.5 s of timeline):
    // the sample's second 2.5 is at 2 s of the timeline; what reads before the clip's start is not shown.
    {
        gssui::TrackStrip strip (1);
        strip.setVisible (true);
        strip.setBounds (0, 0, 834, 41);
        strip.setTrack (trackOf (overviewOf (4, 6.0), { 1.0, 3.5, 2.0, -1.5, true }, 4.0));
        const gss::Particle two[] { particle (Kind::grain, 1, 1, 2.5, 0.0, 0.3), particle (Kind::grain, 1, 1, 0.2, 0.0, 0.3) };
        strip.addGrains (two, 2, t0);
        CHECK (strip.grainsShown() == 1 && std::abs (strip.grainShown (0, t0 + 0.1).at.x - strip.xOfTimeline (2.0)) < 0.5f);
        // (the strip at 41 px: its beads a size smaller than at 66)
        gssui::TrackStrip high (1);
        high.setBounds (0, 0, 834, 66);
        CHECK (strip.beadRadius() < high.beadRadius() && strip.beadRadius() >= 1.0f);
    }
    // The kinds. An attack is no line of its own (2026-11-21, docs/art/strip_polish.html: beside the
    // playheads' lines it was the clutter): its layer's playhead flashes, taller and brighter for a
    // moment; every layer's, for an attack of no layer. A tile a dash along its row, as long as what
    // it reads (5 px at least, 22 at most).
    {
        gssui::TrackStrip strip (0);
        strip.setVisible (true);  // (by itself, in no window)
        strip.setBounds (0, 0, 834, 66);
        strip.setTrack (trackOf (overviewOf (6, 4.0), { 0.0, 4.0, 1.0, 0.0, true }, 4.0));
        GssAudioProcessor::Playheads heads;
        heads.layers = 6;
        heads.main = 3.9;
        heads.level = 1.0f;
        for (int k = 0; k < 6; ++k)
        {
            heads.at[k] = 0.5 + 0.5 * k;
            heads.spray[k] = 0.1;
            heads.gain[k] = 1.0f;
        }
        strip.setSounding (heads);
        strip.advance (t0 - 0.01);
        const auto calm = strip.createComponentSnapshot (strip.getLocalBounds(), true, 1.0f);
        const gss::Particle both[] { particle (Kind::attack, 0, 1, 1.0, 0.01, 0.05), particle (Kind::tile, 0, 4, 3.0, 0.2, 0.2), particle (Kind::tile, 0, 1, 3.5, 0.05, 0.2) };
        strip.addGrains (both, 3, t0);
        strip.advance (t0 + 0.01);
        // (the attack is no grain: only when it was told is kept)
        const auto tile = strip.grainShown (0, t0 + 0.1);
        CHECK (strip.grainsShown() == 2 && tile.kind == Kind::tile);
        CHECK (strip.flareOf (1, t0 + 0.01) > 0.8f && strip.flareOf (1, t0 + 0.5) < 0.02f && strip.flareOf (0, t0 + 0.01) == 0.0f && strip.flareOf (1, t0 - 0.1) == 0.0f);
        CHECK (std::abs (tile.halfWidth - 11.0f) < 0.01f && std::abs (strip.grainShown (1, t0 + 0.1).halfWidth - 0.5f * (strip.xOfTimeline (0.05) - strip.xOfTimeline (0.0))) < 0.01f
               && tile.at.y >= strip.rowArea (4).getY() && tile.at.y <= strip.rowArea (4).getBottom());
        // Drawn: layer 2's line reaches further up than it did; layer 3's does not.
        const auto shot = strip.createComponentSnapshot (strip.getLocalBounds(), true, 1.0f);
        const auto above = [&] (const juce::Image& image, int layer) {
            return brightness (image, strip.xOfTimeline (heads.at[layer]), strip.rowArea (layer).getCentreY() - 6.5f);
        };
        strip.advance (t0 + 0.1);
        const auto later = strip.createComponentSnapshot (strip.getLocalBounds(), true, 1.0f);
        const float dashEnd = brightness (later, tile.at.x + tile.halfWidth - 2.0f, tile.at.y), offDash = brightness (later, tile.at.x, tile.at.y + 6.0f);
        std::printf ("    an attack on layer 2: above its playhead's line %.2f before, %.2f at the attack (layer 3's %.2f and %.2f); a tile's dash %.2f near its end (%.2f under it)\n",
                     above (calm, 1), above (shot, 1), above (calm, 2), above (shot, 2), dashEnd, offDash);
        CHECK (above (shot, 1) > above (calm, 1) + 0.15f && std::abs (above (shot, 2) - above (calm, 2)) < 0.05f && dashEnd > offDash + 0.12f);
        // (an attack of no layer: every layer's)
        const auto every = particle (Kind::attack, 0, -1, 2.0, 0.01, 0.05);
        strip.addGrains (&every, 1, t0);
        CHECK (strip.flareOf (0, t0 + 0.01) > 0.8f && strip.flareOf (5, t0 + 0.01) > 0.8f);
    }
    // What the GPU is handed (docs/art/strip_polish.html, the user's: "the GPU's"), and what the strip
    // itself then draws: its words, its clips' edges and the main playhead's line, on nothing (the
    // renderer's well, waveform and light show through).
    {
        gssui::TrackStrip strip (0);
        strip.setVisible (true);
        strip.setBounds (100, 50, 834, 66);
        const auto overview = overviewOf (6, 4.0);
        strip.setTrack (trackOf (overview, { 0.0, 4.0, 1.0, 0.0, true }, 4.0));
        GssAudioProcessor::Playheads heads;
        heads.layers = 6;
        heads.main = 3.9;
        heads.level = 1.0f;
        for (int k = 0; k < 6; ++k)
        {
            heads.at[k] = 0.5 + 0.5 * k;
            heads.spray[k] = 0.1;
            heads.gain[k] = k == 4 ? 0.0f : 1.0f;
        }
        strip.setSounding (heads);
        const gss::Particle some[] { particle (Kind::grain, 0, 2, 1.0, 0.4, 0.4), particle (Kind::attack, 0, 1, 1.0, 0.01, 0.05), particle (Kind::grain, 0, 3, 2.0, 0.4, 0.4, true),
                                     particle (Kind::tile, 0, 5, 3.0, 0.2, 0.2) };
        strip.addGrains (some, 4, t0);
        strip.advance (t0 + 0.05);
        gssvis::StripLight light;
        strip.exportLight (light);
        const float left = 100.0f, top = 50.0f;
        CHECK (light.area == juce::Rectangle<float> (100.0f, 50.0f, 834.0f, 66.0f) && light.alpha == 1.0f && light.dim > 0.0f && light.numWaves == 1);
        const auto& wave = light.waves[0];
        CHECK (wave.overview == overview && wave.from == 0.0f && wave.to == 1.0f && light.area.contains (wave.area) && wave.area.getY() >= top + 14.0f
               && std::abs (wave.area.getX() - (left + strip.xOfTimeline (0.0))) < 0.01f && std::abs (wave.area.getRight() - (left + strip.xOfTimeline (4.0))) < 0.01f);
        CHECK (light.ticks.size() == 6u && light.grains.size() == 3u);
        if (light.ticks.size() == 6u && light.grains.size() == 3u)
        {
            bool placed = true;
            for (int k = 0; k < 6; ++k)
            {
                const auto& tick = light.ticks[static_cast<std::size_t> (k)];
                const auto row = strip.rowArea (k);
                placed = placed && std::abs (tick.x - (left + strip.xOfTimeline (heads.at[k]))) < 0.01f && std::abs (tick.y - (top + row.getCentreY())) < 0.01f
                         && tick.halfSpray > 15.0f && tick.halfHeight > 2.0f && tick.halfHeight <= 0.5f * row.getHeight() + 0.01f
                         && (k == 1 ? tick.attackAt == t0 : tick.attackAt < 0.0) && (k == 4 ? tick.level < 0.4f : tick.level > 0.9f);
            }
            CHECK (placed);
            const auto &g = light.grains[0], &back = light.grains[1], &tile = light.grains[2];
            std::printf ("    handed to the GPU: 6 playheads, 3 grains; the first from %.1f px over %.1f px (1.0 .. 1.4 s: %.1f over %.1f), the one read backwards over %.1f px\n", g.x,
                         g.dx, left + strip.xOfTimeline (1.0), strip.xOfTimeline (1.4) - strip.xOfTimeline (1.0), back.dx);
            CHECK (std::abs (g.x - (left + strip.xOfTimeline (1.0))) < 0.01f && std::abs (g.dx - (strip.xOfTimeline (1.4) - strip.xOfTimeline (1.0))) < 0.01f && ! g.tile
                   && g.stamp == t0 && std::abs (g.length - 0.4f) < 1.0e-6f && g.y >= top + strip.rowArea (2).getY() && g.y <= top + strip.rowArea (2).getBottom());
            CHECK (std::abs (back.x - (left + strip.xOfTimeline (2.4))) < 0.01f && back.dx < 0.0f && std::abs (back.dx + g.dx) < 0.01f);
            CHECK (tile.tile && std::abs (tile.halfWidth - 11.0f) < 0.01f && tile.light > g.light);
        }
        // Drawn by itself it has its well; with the GPU drawing it, nothing where the well and the grain are.
        const auto at = strip.grainShown (0, t0 + 0.05).at;
        const auto own = strip.createComponentSnapshot (strip.getLocalBounds(), true, 1.0f);
        strip.setGpu (true);
        const auto clear = strip.createComponentSnapshot (strip.getLocalBounds(), true, 1.0f);
        const auto alphaAt = [] (const juce::Image& image, float x, float y) { return image.getPixelAt (static_cast<int> (std::floor (x)), static_cast<int> (std::floor (y))).getAlpha(); };
        const float mainX = strip.xOfTimeline (3.9);
        strip.setPlayhead (3.9);
        const auto withLine = strip.createComponentSnapshot (strip.getLocalBounds(), true, 1.0f);
        std::printf ("    the strip's own picture: alpha %d at the grain and %d in the well drawn by itself; %d and %d with the GPU drawing it; its words %d, the playhead's line %d\n",
                     alphaAt (own, at.x, at.y), alphaAt (own, 600.0f, 40.0f), alphaAt (clear, at.x, at.y), alphaAt (clear, 600.0f, 40.0f), alphaAt (clear, 22.0f, 12.0f),
                     alphaAt (withLine, mainX, 40.0f));
        CHECK (strip.gpu() && alphaAt (own, at.x, at.y) == 255 && alphaAt (own, 600.0f, 40.0f) == 255 && alphaAt (clear, at.x, at.y) < 30 && alphaAt (clear, 600.0f, 40.0f) < 30);
        bool words = false;
        for (int x = 14; x < 120 && ! words; ++x)
            for (int y = 6; y < 20 && ! words; ++y)
                words = clear.getPixelAt (x, y).getAlpha() > 150;
        CHECK (words && alphaAt (withLine, mainX, 40.0f) > 150);
        // (hidden: nothing handed over)
        strip.setVisible (false);
        gssvis::StripLight none;
        strip.exportLight (none);
        CHECK (none.area.isEmpty() && none.ticks.empty() && none.grains.empty());
    }
    // More than a strip shows: so many at most, each layer still there, every attack kept.
    {
        gssui::TrackStrip strip (0);
        strip.setVisible (true);  // (by itself, in no window)
        strip.setBounds (0, 0, 834, 66);
        strip.setTrack (trackOf (overviewOf (6, 4.0), { 0.0, 4.0, 1.0, 0.0, true }, 4.0));
        std::vector<gss::Particle> many;
        for (int i = 0; i < 6000; ++i)
            many.push_back (particle (Kind::grain, 0, i % 6, 0.2 + 3.5 * (i % 997) / 997.0, 0.05, 0.5));
        for (int i = 0; i < 6; ++i)
            many.insert (many.begin() + 900 * i, particle (Kind::attack, 0, -1, 0.5 * i, 0.01, 0.05));
        strip.addGrains (many.data(), static_cast<int> (many.size()), t0);
        strip.advance (t0 + 0.05);
        std::array<int, 6> byLayer {};
        for (int i = 0; i < strip.grainsShown(); ++i)
            ++byLayer[static_cast<std::size_t> (strip.grainShown (i, t0 + 0.05).layer)];
        const int least = *std::min_element (byLayer.begin(), byLayer.end());
        std::printf ("    6000 grains and 6 attacks at once: %d shown (%d aimed at), the layer with the fewest %d; the attacks' flash %.2f\n", strip.grainsShown(),
                     gssui::TrackStrip::aimed, least, strip.flareOf (3, t0 + 0.01));
        CHECK (strip.grainsShown() <= gssui::TrackStrip::aimed && strip.grainsShown() >= 100 && least >= 8 && strip.flareOf (3, t0 + 0.01) > 0.8f);
        // (attacks at a hundred places at once: they take no grain's place, and every layer's is told)
        {
            gssui::TrackStrip flashes (0);
            flashes.setVisible (true);
            flashes.setBounds (0, 0, 834, 66);
            flashes.setTrack (strip.track());
            std::vector<gss::Particle> hits;
            for (int i = 0; i < 100; ++i)
                hits.push_back (particle (Kind::attack, 0, i % 6, 0.1 + 0.035 * i, 0.01, 0.05));
            hits.push_back (particle (Kind::grain, 0, 3, 2.0, 0.1, 0.4));
            flashes.addGrains (hits.data(), static_cast<int> (hits.size()), t0);
            CHECK (flashes.grainsShown() == 1 && flashes.flareOf (0, t0 + 0.01) > 0.8f && flashes.flareOf (5, t0 + 0.01) > 0.8f);
        }
        // Coming all the time (300 a tick, each sounding half a second): still within it, and not gone
        // between: 30 ticks on, about as many.
        int fewest = 1 << 20, most = 0;
        for (int tick = 1; tick <= 90; ++tick)
        {
            const double now = t0 + tick / 60.0;
            std::vector<gss::Particle> more;
            for (int i = 0; i < 300; ++i)
            {
                more.push_back (particle (Kind::grain, 0, i % 6, 0.2 + 3.5 * ((i * 37 + tick * 11) % 997) / 997.0, 0.05, 0.5));
                more.back().stamp = now;
            }
            strip.addGrains (more.data(), 300, now);
            strip.advance (now);
            if (tick > 45)
            {
                fewest = std::min (fewest, strip.grainsShown());
                most = std::max (most, strip.grainsShown());
            }
        }
        std::printf ("    300 a tick for 1.5 s: between %d and %d shown\n", fewest, most);
        CHECK (most <= gssui::TrackStrip::maxGrains && fewest >= 80);
        // How long a strip that full takes to draw.
        juce::Image picture (juce::Image::ARGB, 834, 66, true);
        const auto drawing = [&] (gssui::TrackStrip& which) {
            const int times = 200;
            {
                juce::Graphics g (picture);
                which.paintEntireComponent (g, false);  // (its waveform's picture made)
            }
            const double began = juce::Time::getMillisecondCounterHiRes();
            for (int i = 0; i < times; ++i)
            {
                juce::Graphics g (picture);
                which.paintEntireComponent (g, false);
            }
            return (juce::Time::getMillisecondCounterHiRes() - began) / times;
        };
        gssui::TrackStrip bare (0);
        bare.setVisible (true);
        bare.setBounds (0, 0, 834, 66);
        bare.setTrack (strip.track());
        const double full = drawing (strip), empty = drawing (bare);
        // (into a picture, whose own cost is most of both: what sounds is the difference)
        std::printf ("    a strip that full: %.3f ms to draw into a picture, one with nothing sounding %.3f ms: what sounds on it %.3f ms\n", full, empty, full - empty);
        CHECK (full - empty < 2.0);
    }
    // The playheads: each layer's a tick in its own row where it reads, none in the other rows; the
    // waveform dimmer while the note sounds, as it was once it is over. Classic: a row a band, the
    // low ones at the bottom.
    {
        gssui::TrackStrip strip (0);
        strip.setVisible (true);  // (by itself, in no window)
        strip.setBounds (0, 0, 834, 66);
        strip.setTrack (trackOf (overviewOf (6, 4.0), { 0.0, 4.0, 1.0, 0.0, true }, 4.0));
        const auto silent = strip.createComponentSnapshot (strip.getLocalBounds(), true, 1.0f);
        GssAudioProcessor::Playheads heads;
        heads.layers = 6;
        heads.main = 3.9;
        heads.level = 1.0f;
        for (int k = 0; k < 6; ++k)
        {
            heads.at[k] = 0.5 + 0.5 * k;
            heads.spray[k] = 0.1;
            heads.gain[k] = 1.0f;
        }
        strip.setSounding (heads);
        bool moving = true;
        for (int i = 0; i <= 90; ++i)
            moving = strip.advance (t0 + i / 60.0) && moving;
        CHECK (moving && strip.waveDim() > 0.95f);
        const auto sounding = strip.createComponentSnapshot (strip.getLocalBounds(), true, 1.0f);
        bool ticks = true;
        for (int k = 0; k < 6; ++k)
        {
            const float x = strip.xOfTimeline (heads.at[k]), y = strip.rowArea (k).getCentreY(), other = strip.rowArea ((k + 3) % 6).getCentreY();
            ticks = ticks && brightness (sounding, x, y) > brightness (sounding, x, other) + 0.2f;
        }
        const float waveX = strip.xOfTimeline (3.4), waveY = 44.0f;
        const float before = brightness (silent, waveX, waveY), during = brightness (sounding, waveX, waveY);
        strip.setSounding ({});
        for (int i = 0; i < 120; ++i)
            strip.advance (t0 + 2.0 + i / 60.0);
        const auto after = strip.createComponentSnapshot (strip.getLocalBounds(), true, 1.0f);
        std::printf ("    a note sounding: each layer's tick in its row %s; the waveform %.2f before, %.2f while it sounds, %.2f after\n", ticks ? "yes" : "NO", before, during,
                     brightness (after, waveX, waveY));
        // (dimmer by four tenths, 2026-11-21: by six it was a dull block)
        CHECK (ticks && during < 0.75f * before && during > 0.45f * before && std::abs (brightness (after, waveX, waveY) - before) < 0.02f && ! strip.advance (t0 + 5.0));
        // Classic's grains have no layer, a band: the low ones lower on the strip.
        auto low = particle (Kind::grain, 0, -1, 1.0, 0.1, 0.4), highBand = particle (Kind::grain, 0, -1, 2.0, 0.1, 0.4);
        low.loHz = 100.0f;
        low.hiHz = 200.0f;
        highBand.loHz = 4000.0f;
        highBand.hiHz = 8000.0f;
        low.stamp = highBand.stamp = t0 + 5.0;
        strip.addGrains (&low, 1, t0 + 5.0);
        strip.addGrains (&highBand, 1, t0 + 5.0);
        CHECK (strip.grainsShown() == 2 && strip.grainShown (0, t0 + 5.1).at.y > strip.grainShown (1, t0 + 5.1).at.y + 15.0f);
        // A sample said to have no layers (an analysis without them): one row, what sounds still shown.
        gssui::TrackStrip plain (0);
        plain.setVisible (true);
        plain.setBounds (0, 0, 834, 66);
        plain.setTrack (trackOf (overviewOf (0, 4.0), { 0.0, 4.0, 1.0, 0.0, true }, 4.0));
        plain.addGrains (&low, 1, t0 + 5.0);
        CHECK (plain.rowsShown() == 1 && plain.grainsShown() == 1 && plain.advance (t0 + 5.1) && plain.waveDim() > 0.0f);
    }
    // The light look: ink, darker than what it lies on.
    {
        struct BackToDark
        {
            ~BackToDark() { gssui::useTheme (gssui::Theme::dark()); }
        } backToDark;
        gssui::useTheme (gssui::Theme::light());
        gssui::TrackStrip strip (0);
        strip.setVisible (true);  // (by itself, in no window)
        strip.setBounds (0, 0, 834, 66);
        strip.setTrack (trackOf (overviewOf (6, 4.0), { 0.0, 4.0, 1.0, 0.0, true }, 4.0));
        auto g = particle (Kind::grain, 0, 0, 1.0, 0.4, 0.4);
        strip.addGrains (&g, 1, t0);
        strip.advance (t0 + 0.2);
        const auto at = strip.grainShown (0, t0 + 0.2).at;
        const auto shot = strip.createComponentSnapshot (strip.getLocalBounds(), true, 1.0f);
        std::printf ("    the light look: %.2f at the bead, %.2f beside it\n", brightness (shot, at.x, at.y), brightness (shot, at.x - 14.0f, at.y));
        CHECK (brightness (shot, at.x, at.y) < brightness (shot, at.x - 14.0f, at.y) - 0.25f);
    }

    // The plug-in: the strips have their own copy of what the notes start and of where they read
    // (the windows' is taken by whoever draws them: the GL thread, in a host), each all of it.
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    Player play { p, {}, {} };
    play.run (8, { { 0, on (60) } });
    {
        std::vector<gss::Particle> taken (2048);
        int forWindows = 0, forStrips = 0;
        for (int n = 0; (n = p.takeParticles (taken.data(), 2048)) > 0;)
            forWindows += n;
        for (int n = 0; (n = p.takeStripParticles (taken.data(), 2048)) > 0;)
            forStrips += n;
        const auto heads = p.getStripPlayheads(), same = p.getPlayheads();
        std::printf ("  the strips' copy: %d particles for the windows, %d for the strips; the main playhead at %.3f s and %.3f s\n", forWindows, forStrips, same.main, heads.main);
        CHECK (forWindows > 0 && forStrips == forWindows && heads.layers == same.layers && heads.layers > 0 && heads.main == same.main && heads.at[2] == same.at[2]);
    }
    // In the editor: on MAIN, VOICE and MOD, A's grains on A's strip, none on B's (no sample there);
    // with the spectrum window shown or not; nothing left moving a while after the note.
    p.setEditorMode (0);
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
        auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
        CHECK (e != nullptr);
        if (e == nullptr)
            return;
        for (int page : { 0, 1, 2 })
        {
            e->showPage (page);
            for (int i = 0; i < 16; ++i)
                e->refreshNow();
            play.run (6);
            e->refreshNow();
            const int onA = e->trackStrip (0).grainsShown(), onB = e->trackStrip (1).grainsShown();
            std::printf ("  the editor, page %d (the strips %d px high): %d on A's strip, %d on B's\n", page, e->trackStrip (0).getHeight(), onA, onB);
            CHECK (e->trackStrip (0).isVisible() && onA > 0 && onA <= gssui::TrackStrip::maxGrains && onB == 0 && e->trackStrip (0).waveDim() > 0.0f);
        }
        play.run (4, { { 0, juce::MidiMessage::noteOff (1, 60) } });
        p.reset();
        e->refreshNow();
        const double later = juce::Time::getMillisecondCounterHiRes() * 0.001 + 20.0;
        for (int i = 0; i < 120; ++i)
            e->trackStrip (0).advance (later + i / 60.0);
        CHECK (e->trackStrip (0).grainsShown() == 0 && ! e->trackStrip (0).advance (later + 3.0) && e->trackStrip (0).waveDim() < 0.01f);
    }
    // With the spectrum window shown too (every section shut: the strips at their least height).
    {
        const auto folds = p.getEditorFolds();
        p.setEditorFolds (0);
        std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
        p.setEditorFolds (folds);
        auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
        CHECK (e != nullptr);
        if (e == nullptr)
            return;
        for (int i = 0; i < 16; ++i)
            e->refreshNow();
        Player held { p, {}, {} };
        held.run (10, { { 0, on (60) } });
        e->refreshNow();
        held.run (6);
        e->refreshNow();
        std::printf ("  the editor with the spectrum window %s (the strips %d px high): %d on A's strip\n", e->spectrumShown() >= 0 ? "shown" : "NOT SHOWN",
                     e->trackStrip (0).getHeight(), e->trackStrip (0).grainsShown());
        CHECK (e->spectrumShown() >= 0 && e->trackStrip (0).getHeight() < 50 && e->trackStrip (0).grainsShown() > 0);
        held.run (4, { { 0, juce::MidiMessage::noteOff (1, 60) } });
        p.reset();
    }
    // B's grains on B's strip (all of them from B: none on A's); the simple mode the same.
    p.loadSampleForTests (testSample (rate), rate, "partials B", GssAudioProcessor::slotB);
    CHECK (waitForBuilds (p, 2) && p.hasSample (GssAudioProcessor::slotB));
    setParameter (p, "mixB", 100.0f);
    p.setEditorMode (1);
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
        auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
        CHECK (e != nullptr);
        if (e == nullptr)
            return;
        for (int i = 0; i < 16; ++i)
            e->refreshNow();
        Player again { p, {}, {} };
        again.run (10, { { 0, on (60) } });
        e->refreshNow();
        again.run (6);
        e->refreshNow();
        std::printf ("  the simple mode, all from B: %d on A's strip, %d on B's\n", e->trackStrip (0).grainsShown(), e->trackStrip (1).grainsShown());
        CHECK (e->trackStrip (1).isVisible() && e->trackStrip (1).grainsShown() > 0 && e->trackStrip (0).grainsShown() == 0);
    }
    p.setEditorMode (0);
}

// The tracks' strips on the GPU view, in a real window (only when asked for by name: it opens a
// window for a few seconds; 2026-11-21, docs/art/strip_polish.html, "the GPU's"): with a note held
// the renderer draws each strip's waveform in its track's colour and what sounds on it as light
// (bright pixels in the strip), none left a while after the note; the strip's own picture over it
// has only its words and lines. Saves the frames (gss_gpu_strips*.png in the temp folder; GSS_SHOT_THEME
// =light, GSS_SHOT_SIMPLE as the other pictures; GSS_SHOT_FOLDS the sections open).
void testGpuStrips()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    p.loadSampleForTests (testSample (rate), rate, "partials B", GssAudioProcessor::slotB);
    waitForBuilds (p, 2);
    for (int i = 0; i < 300 && ! p.hasSample (GssAudioProcessor::slotB); ++i)
        waitForBuilds (p, p.getStatus().builds + 1);
    CHECK (p.hasSample (GssAudioProcessor::slotB));
    if (const auto folds = juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_FOLDS", {}); folds.isNotEmpty())
        p.setEditorFolds (folds.getHexValue32());
    setParameter (p, "mixB", 35.0f);
    setParameter (p, "position", 30.0f);
    setParameter (p, "speed", 0.25f);
    setParameter (p, "spray", 0.12f);
    setParameter (p, "density", 4.0f);
    setParameter (p, "shape", juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_STRIPS", {}).startsWith ("tiles") ? 0.6f : 0.15f);
    for (int k = 2; k <= 6; ++k)
        setParameter (p, ("layer" + juce::String (k) + "Offset").toRawUTF8(), -0.22f * static_cast<float> (k - 1));
    struct BackToDark
    {
        ~BackToDark()
        {
            gss::settings::file().deleteFile();
            gssui::useTheme (gssui::Theme::dark());
        }
    } backToDark;
    const bool lightLook = juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_THEME", {}) == "light";
    if (lightLook)
        gss::settings::set ("theme", "light");
    if (juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_SIMPLE", {}).isNotEmpty())
        gss::settings::set ("mode", "simple");
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    juce::DocumentWindow window ("gss GPU strips test", juce::Colours::black, 0);
    window.setUsingNativeTitleBar (true);
    window.setContentNonOwned (editor.get(), true);
    window.setVisible (true);
    Player play { p, {}, {} };
    const auto pump = [&] (double seconds) {
        const double until = juce::Time::getMillisecondCounterHiRes() + seconds * 1000.0;
        while (juce::Time::getMillisecondCounterHiRes() < until)
        {
            play.run (1);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (4);
        }
    };
    play.run (1, { { 0, on (60) } });
    pump (2.0);
    if (! e->gpuViewActive())
    {
        std::printf ("  GPU strips: the GPU view is not on here (%s): skipped\n", e->gpuFailure().isNotEmpty() ? e->gpuFailure().toRawUTF8() : "no frame");
        window.clearContentComponent();
        return;
    }
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory);
    const juce::String tag = juce::SystemStats::getEnvironmentVariable ("GSS_SHOT_TAG", {});
    const auto grab = [&] (const juce::String& name, juce::Image& shot) {
        e->requestGpuSnapshot();
        for (int i = 0; i < 100 && ! e->takeGpuSnapshot (shot); ++i)
            pump (0.02);
        if (! shot.isValid())
            return;
        const float scale = static_cast<float> (shot.getWidth()) / static_cast<float> (std::max (1, editor->getWidth()));
        const auto ui = editor->createComponentSnapshot (editor->getLocalBounds(), true, scale);
        juce::Image full (juce::Image::ARGB, shot.getWidth(), shot.getHeight(), true, juce::SoftwareImageType());
        {
            juce::Graphics g (full);
            g.drawImageAt (shot.convertedToFormat (juce::Image::ARGB), 0, 0);
            g.drawImageAt (ui.convertedToFormat (juce::Image::ARGB), 0, 0);
        }
        const auto out = folder.getChildFile ("gss_gpu_strips" + (tag.isNotEmpty() ? "_" + tag : juce::String()) + "_" + name + ".png");
        out.deleteFile();
        juce::FileOutputStream stream (out);
        juce::PNGImageFormat().writeImageToStream (full, stream);
        std::printf ("  saved %s\n", out.getFullPathName().toRawUTF8());
    };
    // In a strip (the renderer's own picture): how many pixels are lit (bright, as light is),
    // how many in the track's colour (the waveform), of how many.
    struct Seen
    {
        int lit = 0, tinted = 0, total = 0;
    };
    const auto look = [&] (const juce::Image& shot, int track) {
        Seen seen;
        auto& strip = e->trackStrip (track);
        const float scale = static_cast<float> (shot.getWidth()) / static_cast<float> (std::max (1, editor->getWidth()));
        const auto area = editor->getLocalArea (&strip, strip.getLocalBounds()).toFloat().reduced (10.0f, 4.0f) * scale;
        const auto floorColour = gssui::colours::wellLo.get();
        for (int y = juce::roundToInt (area.getY()); y < juce::roundToInt (area.getBottom()); ++y)
            for (int x = juce::roundToInt (area.getX()); x < juce::roundToInt (area.getRight()); ++x)
            {
                const auto c = shot.getPixelAt (x, y);
                ++seen.total;
                const float away = std::abs (c.getPerceivedBrightness() - floorColour.getPerceivedBrightness());
                seen.lit += c.getPerceivedBrightness() > 0.8f ? 1 : 0;  // (brighter than the waveform is)
                const float warm = c.getFloatRed() - c.getFloatBlue();
                seen.tinted += away > 0.08f && (track == 0 ? warm > 0.04f : warm < -0.02f) ? 1 : 0;
            }
        return seen;
    };
    juce::Image sounding;
    grab ("sounding", sounding);
    CHECK (sounding.isValid());
    if (sounding.isValid())
    {
        const auto a = look (sounding, 0), b = look (sounding, 1);
        std::printf ("  GPU strips, a note held: A's strip %d lit and %d in its colour of %d px; B's %d and %d of %d (%d frames, %d grains on A's, %d on B's)\n", a.lit, a.tinted,
                     a.total, b.lit, b.tinted, b.total, e->gpuFrames(), e->trackStrip (0).grainsShown(), e->trackStrip (1).grainsShown());
        // (the brightness and the colours looked for are the dark look's)
        CHECK (e->trackStrip (0).gpu() && e->trackStrip (0).grainsShown() > 0 && (lightLook || (a.lit > 20 && b.lit > 10 && a.tinted > a.total / 50 && b.tinted > b.total / 50)));
    }
    play.run (1, { { 0, off (60) } });
    pump (2.5);
    juce::Image silent;
    grab ("silent", silent);
    if (silent.isValid() && sounding.isValid())
    {
        const auto a = look (silent, 0), was = look (sounding, 0);
        std::printf ("  GPU strips, a while after the note: A's strip %d lit (%d while it sounded), %d in its colour\n", a.lit, was.lit, a.tinted);
        CHECK (e->trackStrip (0).grainsShown() == 0 && (lightLook || (a.lit * 4 < was.lit && a.tinted > a.total / 50)));
    }
    window.clearContentComponent();
}

// Several samples on a track (2026-11-07, the tracks' step 2): a second one on A from 5 s (its
// own slot, analysed and saved as the first), the window showing both clips, the timeline to its
// end; a note in it sounds, one in the gap between them does not; the project keeps it where it
// is; its clip's x takes it off the track.
void testTrackPiecesView()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    const int second = p.freeSlot (0);
    p.loadSampleForTests (testSample (rate), rate, "partials 2", second, 5.0);
    CHECK (second == 2 && waitForBuilds (p, 1) && p.hasSample (second));
    for (int i = 0; i < 300 && p.getOverview (second) == nullptr; ++i)
        waitForBuilds (p, p.getStatus().builds + 1);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    if (e == nullptr)
        return;
    e->refreshNow();
    auto& view = e->sampleView();
    view.setGpu (true);
    e->refreshNow();
    const auto& tr = view.track();
    const auto first = view.clipArea (0), next = view.clipArea (1);
    std::printf ("  track pieces view: timeline %.2f s; clips %.0f..%.0f and %.0f..%.0f px; status '%s'\n", tr.timeline, first.getX(), first.getRight(),
                 next.getX(), next.getRight(), p.getStatus().text.toRawUTF8());
    CHECK (std::abs (tr.timeline - 9.0) < 0.01 && tr.pieces[1].has && next.getX() > first.getRight() + 10.0f);
    // A note at 7 s (in the second clip) against one at 4.5 s (between them).
    const auto noteAt = [&] (double seconds) {
        setParameter (p, "position", static_cast<float> (100.0 * seconds / tr.timeline));
        p.reset();
        Player x { p, {}, {} };
        x.run (static_cast<int> (0.4 * rate) / block, { { 0, on (69) } });
        return x.rmsDb (static_cast<std::size_t> (0.1 * rate), x.left.size());
    };
    const double inSecond = noteAt (7.0), inGap = noteAt (4.5);
    // The project: the second sample and its clip back where they were.
    juce::MemoryBlock saved;
    p.getStateInformation (saved);
    GssAudioProcessor q;
    prepare (q, rate);
    q.setStateInformation (saved.getData(), static_cast<int> (saved.getSize()));
    const bool restored = waitForBuilds (q, 1) && q.hasSample (second) && std::abs (q.getClip (second).start - 5.0) < 1e-9;
    // Its x: off the track.
    const auto x = next.getRight() - 13.0f;
    auto source = juce::Desktop::getInstance().getMainMouseSource();
    const juce::Point<float> at { x, next.getY() + 9.0f };
    view.mouseDown (juce::MouseEvent (source, at, juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view,
                                      juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1, false));
    // ... and the project saved without it, opened again: still off (2026-11-07 review: it came back).
    waitForBuilds (p, p.getStatus().builds + 1);
    juce::MemoryBlock without;
    p.getStateInformation (without);
    GssAudioProcessor r;
    prepare (r, rate);
    r.setStateInformation (without.getData(), static_cast<int> (without.getSize()));
    const bool staysOff = waitForBuilds (r, 1) && ! r.hasSample (second);
    std::printf ("  track pieces view: a note in the second clip %.1f dB, in the gap %.1f dB; restored %s; after its x: %s; reopened without it: %s\n",
                 inSecond, inGap, restored ? "yes" : "NO", p.hasSample (second) ? "still there" : "gone", staysOff ? "gone" : "BACK");
    CHECK (inSecond > -45.0 && inGap < -90.0 && restored && ! p.hasSample (second) && staysOff);
    view.setGpu (false);
}

// The tracks' strips (2026-11-13, docs/art/main_compact.html): a track's clips on the whole
// timeline in a strip 41 px high. A clip is moved by its body, stretched by an edge, trimmed with
// Alt, taken off by its x, its stretch and trim undone by a double click; a press let go where it
// began is a click (the owner's: that track's spectrum), on a clip, between clips or on an empty
// track. It draws its clips' waveforms and the playhead.
void testTrackStrip()
{
    gssui::TrackStrip strip (1);  // (B's)
    strip.setBounds (0, 0, 834, 41);
    const auto overviewOf = [] (double seconds, const char* name) {
        auto o = std::make_shared<GssAudioProcessor::Overview>();
        o->seconds = seconds;
        o->name = name;
        o->waveMax.assign (GssAudioProcessor::Overview::columns, 0.5f);
        o->waveMin.assign (GssAudioProcessor::Overview::columns, -0.5f);
        return o;
    };
    gssui::TrackStrip::Track tr;
    tr.timeline = 10.0;
    tr.pieces[0] = { true, gss::ClipPlace { 0.0, 6.0, 1.0, 0.0, true }, 6.0, "one", overviewOf (6.0, "one") };
    tr.pieces[1] = { true, gss::ClipPlace { 7.0, 9.0, 1.0, -7.0, true }, 2.0, "two", overviewOf (2.0, "two") };
    for (const double edge : { 0.0, 6.0, 7.0, 9.0 })
        tr.edges[static_cast<std::size_t> (tr.numEdges++)] = edge;
    strip.setTrack (tr);

    const float x0 = strip.xOfTimeline (0.0), x10 = strip.xOfTimeline (10.0);
    const double perPx = 10.0 / (x10 - x0);
    const auto first = strip.clipArea (0), second = strip.clipArea (1);
    std::printf ("  track strip: the timeline %.0f..%.0f px; clips %.0f..%.0f and %.0f..%.0f px, %.0f px high\n", x0, x10, first.getX(), first.getRight(),
                 second.getX(), second.getRight(), first.getHeight());
    CHECK (x0 >= 0.0f && x10 <= 834.0f && x10 - x0 > 800.0f);
    CHECK (std::abs (first.getX() - x0) < 0.01f && std::abs (first.getRight() - strip.xOfTimeline (6.0)) < 0.01f && first.getHeight() >= 30.0f
           && first.getY() >= 0.0f && first.getBottom() <= 41.0f);
    CHECK (std::abs (second.getX() - strip.xOfTimeline (7.0)) < 0.01f && strip.clipArea (2).isEmpty());

    struct Got
    {
        int clips = 0, removed = -1, clicks = 0, clicked = -1, slot = -1;
        gss::Clip clip;
    } got;
    strip.onClip = [&] (int slot, const gss::Clip& c) {
        ++got.clips;
        got.slot = slot;
        got.clip = c;
    };
    strip.onRemoveClip = [&] (int slot) { got.removed = slot; };
    strip.onClick = [&] (int track) {
        ++got.clicks;
        got.clicked = track;
    };
    auto source = juce::Desktop::getInstance().getMainMouseSource();
    const auto left = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier);
    const auto event = [&] (juce::Point<float> at, juce::Point<float> down, juce::ModifierKeys mods, int clicks = 1) {
        return juce::MouseEvent (source, at, mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &strip, &strip, juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(),
                                 clicks, at != down);
    };
    const auto drag = [&] (juce::Point<float> from, float dx, juce::ModifierKeys mods) {
        strip.mouseDown (event (from, from, mods));
        if (dx != 0.0f)
            strip.mouseDrag (event (from.translated (dx, 0.0f), from, mods));
        strip.mouseUp (event (from.translated (dx, 0.0f), from, mods.withoutMouseButtons()));
    };

    // A press on a clip's body let go where it began: a click, the clip as it was.
    drag (first.getCentre(), 0.0f, left);
    CHECK (got.clicks == 1 && got.clicked == 1 && got.clips == 0);
    // ... and one that barely moved (a shaky hand): still a click.
    drag (first.getCentre(), 2.0f, left);
    CHECK (got.clicks == 2 && got.clips == 0);
    // Between the clips: a click too.
    drag ({ strip.xOfTimeline (6.5), 20.0f }, 0.0f, left);
    CHECK (got.clicks == 3 && got.clips == 0);

    // Moved by its body, 100 px: B's first sample (slot 1), that much later, as long as it was.
    drag (first.getCentre(), 100.0f, left);
    CHECK (got.clips == 1 && got.slot == 1 && std::abs (got.clip.start - 100.0 * perPx) < 1e-6 && std::abs (got.clip.length - 6.0) < 1e-9 && got.clicks == 3);
    // The second one (slot 1 + 2) moved back 30 px.
    drag (second.getCentre(), -30.0f, left);
    CHECK (got.clips == 2 && got.slot == 3 && std::abs (got.clip.start - (7.0 - 30.0 * perPx)) < 1e-6);
    // Stretched by its right edge, 50 px shorter: it reads all of the sample still.
    drag ({ first.getRight() - 1.0f, first.getCentreY() }, -50.0f, left);
    CHECK (got.clips == 3 && got.slot == 1 && std::abs (got.clip.length - (6.0 - 50.0 * perPx)) < 1e-6 && std::abs (got.clip.to - 6.0) < 1e-9
           && std::abs (got.clip.from) < 1e-9);
    // Trimmed at its left edge with Alt, 40 px: it starts later in the sample, as fast as before.
    drag ({ first.getX() + 1.0f, first.getCentreY() }, 40.0f, left.withFlags (juce::ModifierKeys::altModifier));
    CHECK (got.clips == 4 && std::abs (got.clip.from - 40.0 * perPx) < 1e-6 && std::abs (got.clip.length - (6.0 - 40.0 * perPx)) < 1e-6);
    // An edge pressed and let go: nothing (not a click either).
    drag ({ first.getRight() - 1.0f, first.getCentreY() }, 0.0f, left);
    CHECK (got.clips == 4 && got.clicks == 3);
    // Its x: off the track.
    drag ({ second.getRight() - 13.0f, second.getY() + 9.0f }, 0.0f, left);
    CHECK (got.removed == 3 && got.clicks == 3);
    // A double click on a clip: its stretch and trim undone, where it is.
    strip.mouseDoubleClick (event (second.getCentre(), second.getCentre(), left, 2));
    CHECK (got.clips == 5 && got.slot == 3 && std::abs (got.clip.start - 7.0) < 1e-9 && got.clip.length < 0.0 && got.clip.to < 0.0);

    // A double click as the mouse sends it (down, up, down, up, then the double click): its first
    // press is a click, its second is not one; on a clip the double click takes that click back
    // (the owner hears it again: what it showed is hidden again) and undoes the clip's stretch.
    const auto doubleClick = [&] (juce::Point<float> at) {
        strip.mouseDown (event (at, at, left));
        strip.mouseUp (event (at, at, left.withoutMouseButtons()));
        strip.mouseDown (event (at, at, left, 2));
        strip.mouseUp (event (at, at, left.withoutMouseButtons(), 2));
        strip.mouseDoubleClick (event (at, at, left, 2));
    };
    got.clicks = got.clips = 0;
    doubleClick (first.getCentre());
    CHECK (got.clicks == 2 && got.clips == 1 && got.slot == 1 && got.clip.length < 0.0);
    got.clicks = got.clips = 0;
    doubleClick ({ strip.xOfTimeline (6.5), 20.0f });  // (beside the clips: one click, nothing undone)
    CHECK (got.clicks == 1 && got.clips == 0);
    // A press with the right button: nothing.
    drag (first.getCentre(), 0.0f, juce::ModifierKeys (juce::ModifierKeys::rightButtonModifier));
    CHECK (got.clicks == 1 && got.clips == 0);

    // What it draws: the waveforms where the clips are (and not between them), the playhead's line.
    const auto picture = [&] { return strip.createComponentSnapshot (strip.getLocalBounds(), true, 1.0f).convertedToFormat (juce::Image::ARGB); };
    const auto lit = [] (const juce::Image& im, float xFrom, float xTo) {
        int n = 0;
        for (int x = juce::roundToInt (xFrom); x < juce::roundToInt (xTo); ++x)
            for (int y = 12; y < 30; ++y)
                n += im.getPixelAt (x, y).getBrightness() > 0.25f ? 1 : 0;
        return n;
    };
    const juce::Image still = picture();
    const int inClip = lit (still, first.getX() + 20.0f, first.getRight() - 20.0f), between = lit (still, strip.xOfTimeline (6.2), strip.xOfTimeline (6.8));
    strip.setPlayhead (6.5);
    const juce::Image playing = picture();
    const int line = lit (playing, strip.xOfTimeline (6.5) - 2.0f, strip.xOfTimeline (6.5) + 2.0f);
    std::printf ("  track strip: %d bright pixels in the first clip, %d between the clips, %d on the playhead's line\n", inClip, between, line);
    CHECK (inClip > 2000 && between == 0 && line >= 15);

    // An empty track: its hint, and a click anywhere (the owner loads a sample).
    strip.setPlayhead (-1.0);
    strip.setTrack ({});
    strip.setHint ("Drop a sample here");
    CHECK (strip.clipArea (0).isEmpty());
    got.clicks = got.clips = 0;
    drag ({ 400.0f, 20.0f }, 0.0f, left);
    CHECK (got.clicks == 1 && got.clips == 0);
    doubleClick ({ 400.0f, 20.0f });  // (the owner's file dialog: asked for once, not twice)
    CHECK (got.clicks == 2 && got.clips == 0);
    const juce::Image empty = picture();
    CHECK (lit (empty, 0.0f, 400.0f) > 20);  // (the hint's letters)

    // The A/B mix beside the strips: a fader as high as both, A at its top, B at its bottom; a
    // press puts it there (one gesture), a double click back where it starts.
    GssAudioProcessor p;
    auto* mixB = p.getState().getParameter ("mixB");
    const auto mixNow = [&] { return p.getState().getRawParameterValue ("mixB")->load(); };
    gssui::MixFader fader (*mixB);
    fader.setBounds (0, 0, 54, 90);
    const auto travel = fader.travel();
    const auto press = [&] (float y, int clicks = 1) {
        const juce::Point<float> at { 27.0f, y };
        const juce::MouseEvent e (source, at, left, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &fader, &fader, juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), clicks,
                                  false);
        if (clicks > 1)
            return fader.mouseDoubleClick (e);
        fader.mouseDown (e);
        fader.mouseUp (e);
    };
    CHECK (travel.getHeight() > 40.0f && travel.getY() >= 12.0f && travel.getBottom() <= 78.0f);
    press (travel.getY());
    const float top = mixNow();
    press (travel.getBottom());
    const float bottom = mixNow();
    press (travel.getY() + travel.getHeight() * 0.25f);
    const float quarter = mixNow();
    press (travel.getCentreY(), 2);
    std::printf ("  mix fader: its top %.1f %%, its bottom %.1f %%, a quarter down %.1f %%, after a double click %.1f %%\n", top, bottom, quarter, mixNow());
    CHECK (std::abs (top) < 0.01f && std::abs (bottom - 100.0f) < 0.01f && std::abs (quarter - 25.0f) < 0.6f
           && std::abs (mixNow() - mixB->convertFrom0to1 (mixB->getDefaultValue())) < 0.01f);
    CHECK (std::abs (fader.shareB() - mixB->getDefaultValue()) < 1.0e-4f);
    setParameter (p, "mixB", 70.0f);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
    CHECK (std::abs (fader.shareB() - 0.7f) < 1.0e-3f);  // (it follows the parameter)
}

// The type and the layers' table (2026-11-14; docs/art/main_compact.html, UI_PLAN step 2b). On
// MAIN, VOICE and MOD what is written can be read on a 1366 x 768 laptop: nothing under 11.5 px,
// names as written (a capital first, not small capitals), every name and value in the room it
// has, none over another, all inside the window. The layers are a table: a row for each thing (its
// name written once), a column a layer, each cell a small fader and its value (no unit: the row
// says what it is); a layer's lamp, number, M and S at its column's head, its Freeze at its foot;
// the columns past the sample's layers dimmed.
void testReadableType()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    p.setEditorFolds (0x7f & ~(1 << 2));  // (every section open but HARMONY: the layers' table read; HARMONY after it)
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    const auto settle = [&] {
        for (int i = 0; i < 12; ++i)
            e->refreshNow();
    };
    std::vector<juce::Component*> all;
    const std::function<void (juce::Component&)> collect = [&] (juce::Component& c) {
        for (auto* child : c.getChildren())
            if (child->isVisible() && child->getAlpha() > 0.5f)
            {
                all.push_back (child);
                collect (*child);
            }
    };
    const auto look = [&] {
        settle();
        all.clear();
        collect (*editor);
    };
    const auto place = [&] (juce::Component* c) { return editor->getLocalArea (c, c->getLocalBounds()); };
    const auto letters = [] (const juce::String& s) {
        int n = 0;
        for (auto c = s.getCharPointer(); ! c.isEmpty(); ++c)
            n += juce::CharacterFunctions::isLetter (*c) ? 1 : 0;
        return n;
    };
    // What a page writes in labels (names, values, the boxes' choices): each one's size, that it
    // is in its room, where its words lie.
    struct Written
    {
        juce::String text;
        juce::Rectangle<float> words;
    };
    const auto readPage = [&] (const char* name) {
        look();
        std::vector<Written> written;
        int small = 0, squeezed = 0, capitals = 0, outside = 0;
        for (auto* c : all)
        {
            const auto at = place (c);
            if (! at.isEmpty() && ! editor->getLocalBounds().contains (at))
            {
                ++outside;
                std::printf ("  type: %s: a %s outside the window (%s)\n", name, typeid (*c).name(), at.toString().toRawUTF8());
            }
            auto* l = dynamic_cast<juce::Label*> (c);
            if (l == nullptr || l->getText().trim().isEmpty() || l->getWidth() <= 0)
                continue;
            const auto font = l->getFont();
            const juce::String text = l->getText();
            if (font.getHeight() < 11.49f)
            {
                ++small;
                std::printf ("  type: %s: \"%s\" at %.1f px\n", name, text.toRawUTF8(), static_cast<double> (font.getHeight()));
            }
            if (letters (text) >= 4 && text == text.toUpperCase())
            {
                ++capitals;
                std::printf ("  type: %s: \"%s\" in capitals\n", name, text.toRawUTF8());
            }
            const auto room = l->getBorderSize().subtractedFrom (at).toFloat();
            const float w = juce::GlyphArrangement::getStringWidth (font, text);
            const bool lines = room.getHeight() >= 1.9f * font.getHeight();  // (a hint: it wraps)
            if (! lines && w * 0.95f > room.getWidth())
            {
                ++squeezed;
                std::printf ("  type: %s: \"%s\" needs %.0f px, has %.0f (of %d)\n", name, text.toRawUTF8(), static_cast<double> (w), static_cast<double> (room.getWidth()), at.getWidth());
            }
            if (lines)
                continue;
            const auto j = l->getJustificationType();
            const float used = std::min (w, room.getWidth());
            const float x = j.testFlags (juce::Justification::left) ? room.getX() : j.testFlags (juce::Justification::right) ? room.getRight() - used : room.getCentreX() - 0.5f * used;
            written.push_back ({ text, { x, room.getCentreY() - 0.5f * font.getHeight() + 1.0f, used, font.getHeight() - 2.0f } });
        }
        int over = 0;
        for (std::size_t i = 0; i < written.size(); ++i)
            for (std::size_t k = i + 1; k < written.size(); ++k)
                if (written[i].words.reduced (0.5f).intersects (written[k].words.reduced (0.5f)))
                {
                    ++over;
                    std::printf ("  type: %s: \"%s\" over \"%s\"\n", name, written[i].text.toRawUTF8(), written[k].text.toRawUTF8());
                }
        std::printf ("  type: %s: %d labels; %d under 11.5 px, %d in capitals, %d without room, %d over another, %d parts outside the window\n", name,
                     static_cast<int> (written.size()), small, capitals, squeezed, over, outside);
        CHECK (small == 0 && capitals == 0 && squeezed == 0 && over == 0 && outside == 0);
        return written;
    };
    const auto said = [] (const std::vector<Written>& written, const char* text) {
        int n = 0;
        for (const auto& w : written)
            n += w.text == text ? 1 : 0;
        return n;
    };
    const auto byId = [&] (const juce::String& id) -> juce::Component* {
        for (auto* c : all)
            if (c->getComponentID() == id)
                return c;
        return nullptr;
    };

    // MAIN (Modern, the sample's six layers; a layer's cells at the longest values they can say).
    setParameter (p, "layer1Offset", -2.0f);
    setParameter (p, "layer1Speed", 0.25f);
    setParameter (p, "layer1Volume", -60.0f);
    setParameter (p, "layer1MixB", -100.0f);
    setParameter (p, "density", 1.0e6f);    // (their longest values: the parameters clamp them)
    setParameter (p, "attack", 1.0e6f);
    e->showPage (0);
    const auto mainWritten = readPage ("MAIN");
    CHECK (said (mainWritten, "-2.000") == 1 && said (mainWritten, "-100.0") == 1 && said (mainWritten, "-60.0") == 1);
    // (2026-11-18: the word "Key" before the key's two boxes gave its room to the preset's slot)
    CHECK (said (mainWritten, "Position") == 1 && said (mainWritten, "Density") == 1 && said (mainWritten, "Release") == 1 && said (mainWritten, "Key") == 0);
    // ... its main row: the knobs left to right, none nearer the next than 62 px, inside the content's edges.
    {
        const char* row[] { "position", "speed", "spray", "transientProtect", "shape", "density", "grainLength", "snap", "attack", "decay", "sustain", "release", "velocityDepth" };
        int last = -100;
        bool ordered = true;
        for (const char* id : row)
        {
            auto* k = byId (id);
            CHECK (k != nullptr);
            if (k == nullptr)
                return;
            const int cx = place (k).getCentreX();
            if (! (cx >= last + 62 && place (k).getX() >= 20 && place (k).getRight() <= 1180))
                std::printf ("  type: MAIN's row: %s at %s (the one before it at %d)\n", id, place (k).toString().toRawUTF8(), last);
            ordered = ordered && cx >= last + 62 && place (k).getX() >= 20 && place (k).getRight() <= 1180;
            last = cx;
        }
        CHECK (ordered);
    }
    // ... the layers: a table.
    {
        const char* rows[] { "Offset", "Speed", "Spray", "Volume", "MixB" };
        bool table = true, units = false;
        int y0 = 0;
        for (int r = 0; r < 5; ++r)
            for (int k = 1; k <= 8; ++k)
            {
                auto* s = dynamic_cast<juce::Slider*> (byId ("layer" + juce::String (k) + rows[r]));
                CHECK (s != nullptr);
                if (s == nullptr)
                    return;
                const auto at = place (s), first = place (byId (juce::String ("layer1") + rows[r])), top = place (byId ("layer" + juce::String (k) + "Offset"));
                if (r == 0 && k == 1)
                    y0 = at.getY();
                table = table && s->getSliderStyle() == juce::Slider::LinearHorizontal && s->getTextBoxPosition() == juce::Slider::TextBoxRight
                        && at.getY() == first.getY() && at.getX() == first.getX() + 108 * (k - 1) && at.getY() == top.getY() + 25 * r && at.getRight() <= 1176
                        && s->isEnabled() == (k <= 6);
                units = units || s->getTextFromValue (s->getValue()).containsAnyOf (" dBsx%");
            }
        CHECK (table);
        CHECK (! units);
        bool heads = true;
        for (int k = 1; k <= 8; ++k)
        {
            const juce::String id = "layer" + juce::String (k);
            auto* mute = dynamic_cast<juce::ToggleButton*> (byId (id + "Mute"));
            auto* solo = dynamic_cast<juce::ToggleButton*> (byId (id + "Solo"));
            auto* freeze = dynamic_cast<juce::ToggleButton*> (byId (id + "Freeze"));
            CHECK (mute != nullptr && solo != nullptr && freeze != nullptr);
            if (mute == nullptr || solo == nullptr || freeze == nullptr)
                return;
            const auto column = place (byId (id + "Offset"));
            heads = heads && place (mute).getBottom() <= y0 + 2 && place (solo).getX() > place (mute).getX() && place (solo).getRight() <= column.getRight() + 4
                    && place (mute).getX() >= column.getX() && place (freeze).getY() >= y0 + 5 * 25 - 2 && place (freeze).getX() >= column.getX() - 2
                    && place (freeze).getRight() <= column.getRight() + 4 && freeze->getButtonText().isEmpty();
        }
        CHECK (heads);
        // (each row's name once: Offset, Speed and Spray are also the three knobs' beside the table)
        CHECK (said (mainWritten, "Volume") == 1 && said (mainWritten, "A / B") == 1 && said (mainWritten, "Freeze") == 1 && said (mainWritten, "Offset") == 2);
        for (const auto& w : mainWritten)
            if (w.text == "Volume")
                CHECK (std::abs (w.words.getCentreY() - static_cast<float> (place (byId ("layer1Volume")).getCentreY())) <= 2.5f && w.words.getX() < static_cast<float> (place (byId ("layer1Volume")).getX()));
        // (a fader moved: the layer's own parameter, its value written beside it)
        auto* volume = dynamic_cast<juce::Slider*> (byId ("layer2Volume"));
        volume->setValue (-6.0, juce::sendNotificationSync);
        CHECK (std::abs (p.getState().getRawParameterValue ("layer2Volume")->load() + 6.0f) < 0.06f && volume->getTextFromValue (volume->getValue()) == "-6.0");
    }
    // (2026-11-26) MAIN with HARMONY open (the layers fold to make its room), a chord coming in.
    e->toggleFoldForTests (2);
    setParameter (p, "chordChannel", 2.0f);
    setParameter (p, "snapToChord", 1.0f);
    const auto harmonyWritten = readPage ("MAIN, HARMONY");
    CHECK (said (harmonyWritten, "Chord in") == 1 && said (harmonyWritten, "Snap speed") == 1 && said (harmonyWritten, "Bend range") == 1);  // (2026-11-30: Tune noise on the main row)
    e->toggleFoldForTests (2);
    // MAIN in Classic (the curves in the layers' place), VOICE and MOD.
    setParameter (p, "layerMode", 1.0f);
    readPage ("MAIN, Classic");
    setParameter (p, "layerMode", 0.0f);
    // (2026-11-30: VOICE a fold of MAIN's: its tone and its tempo sync)
    e->toggleFoldForTests (4);
    const auto voiceWritten = readPage ("MAIN, VOICE");
    CHECK (said (voiceWritten, "Cutoff") == 1 && said (voiceWritten, "Grain every") == 1);
    e->toggleFoldForTests (4);
    e->showPage (2);
    const auto modWritten = readPage ("MOD");
    CHECK (said (modWritten, "Macro 1") == 1);
}

// The type of the whole interface (2026-11-14, UI_PLAN step 2b, its second part: SPACE's and FX's
// column and the room). Every page and every view of SPACE's and FX's controls, drawn: no text
// asked for under 11.5 px. What the column writes itself (its notes, names and states): in the room
// it has when it is one line, and capitals only where the letters are spaced (a heading).
void testReadableSpace()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    p.setEditorFolds (0x7f);
    for (const char* on : { "fogOn", "glass1On", "wellOn", "stringsOn" })
        setParameter (p, on, 1.0f);
    setParameter (p, "layer2Motion", 1.0f);
    setParameter (p, "layer2Volume", -24.0f);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    using Kind = gssui::SpaceSelection::Kind;
    const auto letters = [] (const juce::String& s) {
        int n = 0;
        for (auto c = s.getCharPointer(); ! c.isEmpty(); ++c)
            n += juce::CharacterFunctions::isLetter (*c) ? 1 : 0;
        return n;
    };
    int views = 0;
    const auto drawn = [&] (const juce::String& name, gssui::SpaceControls* controls, const std::function<void()>& show) {
        gssui::smallestTypeAsked (true);
        show();
        for (int i = 0; i < 16; ++i)
            e->refreshNow();
        const auto picture = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
        const float least = gssui::smallestTypeAsked();
        int capitals = 0, squeezed = 0, written = 0;
        if (controls != nullptr)
            for (const auto& w : controls->wordsForTests())
            {
                const juce::String text = (w.text ? w.text() : juce::String()).replace ("**", "");
                if (text.trim().isEmpty())
                    continue;
                ++written;
                if (letters (text) >= 4 && text == text.toUpperCase() && w.font.getExtraKerningFactor() < 0.08f)
                {
                    ++capitals;
                    std::printf ("  type: %s: \"%s\" in capitals\n", name.toRawUTF8(), text.toRawUTF8());
                }
                const float needs = juce::GlyphArrangement::getStringWidth (w.font, text);
                if (! w.wrap && needs * 0.97f > w.area.getWidth())
                {
                    ++squeezed;
                    std::printf ("  type: %s: \"%s\" needs %.0f px, has %.0f\n", name.toRawUTF8(), text.toRawUTF8(), static_cast<double> (needs), static_cast<double> (w.area.getWidth()));
                }
            }
        if (least < 11.49f || capitals > 0 || squeezed > 0)
            std::printf ("  type: %s: the smallest text %.1f px; of %d written by the column %d in capitals, %d without room\n", name.toRawUTF8(), static_cast<double> (least),
                         written, capitals, squeezed);
        CHECK (picture.isValid() && least >= 11.49f && capitals == 0 && squeezed == 0);
        ++views;
    };
    // The room's box for the thing under the mouse: drawn (its words counted by `drawn`), wide
    // enough for its longest line, inside the room.
    const auto hovered = [&] (const juce::String& name, int which) {
        auto& room = e->spaceView();
        drawn (name, nullptr, [&] { room.setHoverForTests (which); });
        const auto box = room.hoverDrawnForTests();
        const bool fits = box.box > 0.0f && box.text + 14.0f <= box.box + 0.5f && box.right <= static_cast<float> (room.getWidth()) - 7.5f;
        if (! fits)
            std::printf ("  type: %s: its box %.0f px wide (to %.0f of %d), its longest line %.0f\n", name.toRawUTF8(), static_cast<double> (box.box),
                         static_cast<double> (box.right), room.getWidth(), static_cast<double> (box.text));
        CHECK (fits);
        room.setHoverForTests (-1);
    };
    const auto press = [&] (gssui::SpaceControls& controls, const char* name) {
        if (auto* c = controls.controlForTests (name))
        {
            const auto at = c->getLocalBounds().getCentre().toFloat();
            c->mouseUp (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys(), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, c, c,
                                          juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1, false));
        }
    };
    for (const int layers : { 6, 16 })
    {
        if (layers == 16)
        {
            const int before = p.getStatus().builds;
            setParameter (p, "layers", 16.0f);
            waitForBuilds (p, before + 1);
            for (int i = 0; i < 300 && p.getStatus().busy; ++i)
                waitForBuilds (p, p.getStatus().builds + 1);
        }
        const juce::String n = juce::String (layers) + " layers, ";
        drawn (n + "MAIN", nullptr, [&] { e->showPage (0); });
        drawn (n + "VOICE", nullptr, [&] { e->showPage (1); });
        drawn (n + "MOD", nullptr, [&] { e->showPage (2); });
        auto& space = e->spaceControlsForTests (false);
        auto& fx = e->spaceControlsForTests (true);
        drawn (n + "SPACE all", &space, [&] { e->showPage (3); space.select (Kind::all); });
        drawn (n + "SPACE layer", &space, [&] { space.select (Kind::layer, 1); });
        hovered (n + "SPACE layer, the mouse on layer 2", 1);
        drawn (n + "SPACE attacks", &space, [&] { space.select (Kind::attacks); });
        drawn (n + "SPACE presets", &space, [&] { space.select (Kind::all); for (int i = 0; i < 6; ++i) e->refreshNow(); press (space, "Presets"); });
        press (space, "Presets");
        drawn (n + "FX all", &fx, [&] { e->showPage (4); fx.select (Kind::all); });
        hovered (n + "FX all, the mouse on the well", gssui::SpaceView::wellObject);
        hovered (n + "FX all, the mouse on the strings", gssui::SpaceView::stringsObject);
        hovered (n + "FX all, the mouse on the glass", gssui::SpaceView::paneObject);
        hovered (n + "FX all, the mouse on the fog", gssui::SpaceView::fogObject);
        drawn (n + "FX layer", &fx, [&] { fx.select (Kind::layer, 1); });
        drawn (n + "FX layer, particles", &fx, [&] { press (fx, "Fold Particles"); });
        drawn (n + "FX well", &fx, [&] { fx.select (Kind::well); });
        drawn (n + "FX fog", &fx, [&] { fx.select (Kind::fog); });
        drawn (n + "FX strings", &fx, [&] { fx.select (Kind::strings); });
        drawn (n + "FX glass", &fx, [&] { fx.select (Kind::glass); });
        drawn (n + "FX sounds", &fx, [&] { fx.select (Kind::all); for (int i = 0; i < 6; ++i) e->refreshNow(); press (fx, "Sound presets"); });
        press (fx, "Sound presets");
        drawn (n + "FX rooms", &fx, [&] { for (int i = 0; i < 6; ++i) e->refreshNow(); press (fx, "Room presets"); });
        press (fx, "Room presets");
    }
    std::printf ("  type: %d views drawn\n", views);
}

// VOICE and MOD in the 680 px (2026-11-14, UI_PLAN step 2d). MOD: however many routes are in use,
// the tracks keep their two strips: a column of routes has as many rows as the page's other
// sections leave (9 since 2026-11-26: pitch bend and the chord input gone to MAIN's HARMONY), and
// more routes stand in more columns (4 at most). VOICE: the spectrum there is the least it can be (120 px): the software view
// gives the layers' rows the waveform's room (the strip above already shows it).
void testVoiceAndModFit()
{
    using namespace gsslayout;
    bool keeps = true, holds = true;
    for (int used = 0; used <= 16; ++used)
    {
        const auto r = routesLayout (used);
        const int items = std::max (1, used);  // (2026-11-18: no row to add another)
        const float stack = stackHeight (pageSections (2, used), { 1.0f, 1.0f });
        keeps = keeps && windowsHeight (stack) >= 2.0f * trackStrip + trackGap - 0.01f;
        holds = holds && r.columns >= 1 && r.columns <= 4 && r.rows >= 1 && r.rows <= routeRowsMax () && r.rows * r.columns >= items
                && (r.columns == 1 || (r.columns - 1) * r.rows < items);
    }
    CHECK (keeps);
    CHECK (holds);
    CHECK (routeRowsMax() == 9 && routesLayout (0).rows == 1 && routesLayout (3).columns == 1 && routesLayout (3).rows == 3 && routesLayout (9).columns == 1
           && routesLayout (10).columns == 2 && routesLayout (16).columns == 2);

    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    p.setEditorFolds (0x7f);
    for (int k = 1; k <= 7; ++k)
        setParameter (p, ("mod" + juce::String (k) + "Source").toRawUTF8(), static_cast<float> (k));
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    const auto settle = [&] {
        for (int i = 0; i < 12; ++i)
            e->refreshNow();
    };
    std::vector<juce::Component*> all;
    const std::function<void (juce::Component&)> collect = [&] (juce::Component& c) {
        for (auto* child : c.getChildren())
            if (child->isVisible() && child->getAlpha() > 0.5f)
            {
                all.push_back (child);
                collect (*child);
            }
    };
    const auto byId = [&] (const juce::String& id) -> juce::Component* {
        for (auto* c : all)
            if (c->getComponentID() == id)
                return c;
        return nullptr;
    };
    const auto place = [&] (juce::Component* c) { return editor->getLocalArea (c, c->getLocalBounds()); };
    // MOD, seven routes, everything open: two columns of four rows; the strips their 41 px; every
    // route's boxes inside the window, the second column right of the first.
    e->showPage (2);
    settle();
    collect (*editor);
    CHECK (e->trackStrip (0).getHeight() >= 40 && e->trackStrip (1).getHeight() >= 40 && e->trackStrip (1).getBottom() < place (byId ("lfo1Shape")).getY());
    bool rows = true;
    for (int k = 1; k <= 7; ++k)
    {
        auto* source = byId ("route" + juce::String (k) + "Source");   // (2026-11-18: the list's names, no boxes)
        auto* target = byId ("route" + juce::String (k) + "Target");
        auto* depth = byId ("mod" + juce::String (k) + "Range");  // (2026-11-28: the two ends dragged)
        CHECK (source != nullptr && target != nullptr && depth != nullptr);
        if (source == nullptr || target == nullptr || depth == nullptr)
            return;
        const auto first = place (byId ("route1Source"));  // (2026-11-26: nine rows a column; seven in one)
        rows = rows && place (source).getX() == first.getX() && place (source).getY() == first.getY() + 28 * (k - 1) && place (target).getX() > place (source).getRight()
               && place (depth).getX() > place (target).getRight() && place (depth).getRight() <= 1176 && place (depth).getBottom() <= 680 - 18;
    }
    CHECK (rows);
    // ... the macros folded: one column of seven rows and the one to add another, the strips still whole.
    p.setEditorFolds (0x7f & ~(1 << 4));
    std::unique_ptr<juce::AudioProcessorEditor> second (p.createEditor());
    auto* e2 = dynamic_cast<GssAudioProcessorEditor*> (second.get());
    e2->showPage (2);
    for (int i = 0; i < 12; ++i)
        e2->refreshNow();
    all.clear();
    for (auto* child : second->getChildren())
        if (child->isVisible())
        {
            all.push_back (child);
            collect (*child);
        }
    const auto place2 = [&] (juce::Component* c) { return second->getLocalArea (c, c->getLocalBounds()); };
    CHECK (byId ("route7Source") != nullptr && byId ("route1Source") != nullptr);
    if (byId ("route7Source") != nullptr && byId ("route1Source") != nullptr)
        CHECK (place2 (byId ("route7Source")).getX() == place2 (byId ("route1Source")).getX() && place2 (byId ("route7Source")).getY() == place2 (byId ("route1Source")).getY() + 6 * 28
               && e2->trackStrip (0).getHeight() >= 40);

    // MAIN, every fold shut: the spectrum; the software view's rows 9 px a layer at least (2026-11-30: no VOICE page).
    p.setEditorFolds (0x60);
    std::unique_ptr<juce::AudioProcessorEditor> third (p.createEditor());
    auto* e3 = dynamic_cast<GssAudioProcessorEditor*> (third.get());
    CHECK (e3 != nullptr);
    if (e3 == nullptr)
        return;
    e3->showPage (0);
    for (int i = 0; i < 12; ++i)
        e3->refreshNow();
    const auto& view = e3->sampleView();
    std::printf ("  main, folded: the spectrum %d px high, %d shown; its rows %d px for 6 layers\n", view.getHeight(), e3->spectrumShown(), view.rowsHeightForTests());
    CHECK (e3->spectrumShown() == GssAudioProcessor::slotA && view.getHeight() >= 119 && (view.gpu() || view.rowsHeightForTests() >= 6 * 9));
}

// The light look (2026-11-14, UI_PLAN decisions 16, 17, 27; docs/art/main_compact.html): a second
// column of the colour table (plaster and milk resin, what is light in the dark look is ink here);
// chosen with a button in the top bar; kept in a settings file that belongs to no project, so
// every project and every instance opens in it; the editors open in this process change at once.
void testLightTheme()
{
    // (whatever happens below: the tests after this one in the dark look, the settings' file gone)
    struct BackToDark
    {
        ~BackToDark()
        {
            gss::settings::file().deleteFile();
            gssui::useTheme (gssui::Theme::dark());
        }
    } backToDark;
    // The settings: a file of the tests' own (main() set it); what is written is read again.
    const auto file = gss::settings::file();
    CHECK (file.getFullPathName().containsIgnoreCase ("gss_plugin_tests"));
    file.deleteFile();
    CHECK (gss::settings::get ("theme", "dark") == "dark");
    CHECK (gss::settings::set ("theme", "light"));
    CHECK (file.existsAsFile() && gss::settings::get ("theme", "dark") == "light" && gss::settings::get ("other", "x") == "x");

    // The table's light column: every role there; the space light, what is written dark.
    const auto& dark = gssui::Theme::dark();
    const auto& light = gssui::Theme::light();
    CHECK (! dark.isLight && light.isLight);
    for (const auto& role : gssui::Theme::roles())
        CHECK ((light.*role.colour).isOpaque());
    const auto contrast = [] (juce::Colour a, juce::Colour b) {
        const auto lum = [] (juce::Colour c) {
            const auto lin = [] (float v) { return v <= 0.03928f ? v / 12.92f : std::pow ((v + 0.055f) / 1.055f, 2.4f); };
            return 0.2126f * lin (c.getFloatRed()) + 0.7152f * lin (c.getFloatGreen()) + 0.0722f * lin (c.getFloatBlue());
        };
        const float la = lum (a), lb = lum (b);
        return (std::max (la, lb) + 0.05f) / (std::min (la, lb) + 0.05f);
    };
    std::printf ("  light: text on the background %.1f : 1, names %.1f, what is not chosen %.1f (dark: %.1f, %.1f, %.1f)\n", static_cast<double> (contrast (light.text, light.background)),
                 static_cast<double> (contrast (light.dim, light.background)), static_cast<double> (contrast (light.ash, light.background)),
                 static_cast<double> (contrast (dark.text, dark.background)), static_cast<double> (contrast (dark.dim, dark.background)),
                 static_cast<double> (contrast (dark.ash, dark.background)));
    CHECK (light.background.getBrightness() > 0.8f && contrast (light.text, light.background) > 10.0f && contrast (light.dim, light.background) > 4.5f
           && contrast (light.ash, light.background) > 2.4f && contrast (dark.dim, dark.background) > 4.5f);
    // (the layers: warm to cool in both, light in the dark look, ink in the light one)
    gssui::useTheme (light);
    const auto warm = gssui::colours::layer (0, 6), cool = gssui::colours::layer (5, 6);
    gssui::useTheme (dark);
    CHECK (warm.getBrightness() < 0.5f && cool.getBrightness() < 0.5f && warm.getRed() > warm.getBlue() && cool.getBlue() > cool.getRed()
           && gssui::colours::layer (0, 6).getBrightness() > 0.8f);

    // An editor opens in what the settings say.
    const double rate = 48000.0;
    GssAudioProcessor p, q;
    prepare (p, rate);
    prepare (q, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    p.setEditorFolds (0x7f);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr && &gssui::theme() == &light);
    if (e == nullptr)
        return;
    const auto settle = [] (GssAudioProcessorEditor& ed) {
        for (int i = 0; i < 12; ++i)
            ed.refreshNow();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
    };
    // What its labels are written in: against the background, readable (every page, both looks).
    const auto readable = [&] (juce::AudioProcessorEditor& ed, const gssui::Theme& look, const char* name) {
        std::vector<juce::Component*> all;
        const std::function<void (juce::Component&)> collect = [&] (juce::Component& c) {
            for (auto* child : c.getChildren())
                if (child->isVisible() && child->getAlpha() > 0.5f)
                {
                    all.push_back (child);
                    collect (*child);
                }
        };
        collect (ed);
        int labels = 0, faint = 0;
        for (auto* c : all)
            if (auto* l = dynamic_cast<juce::Label*> (c); l != nullptr && l->getText().trim().isNotEmpty() && l->isEnabled())
            {
                ++labels;
                const auto ink = l->findColour (juce::Label::textColourId);
                if (contrast (ink.withAlpha (1.0f), look.background) < 2.4f)
                {
                    ++faint;
                    std::printf ("  light: %s: \"%s\" in %s\n", name, l->getText().toRawUTF8(), ink.toDisplayString (true).toRawUTF8());
                }
            }
        CHECK (labels > 20 && faint == 0);
    };
    const auto corner = [] (juce::AudioProcessorEditor& ed) {
        return ed.createComponentSnapshot (ed.getLocalBounds(), true, 1.0f).getPixelAt (4, ed.getHeight() - 30);
    };
    for (const int page : { 0, 1, 2 })
    {
        e->showPage (page);
        settle (*e);
        readable (*editor, light, "the light look");
    }
    CHECK (corner (*editor).getBrightness() > 0.8f);

    // The button: the other look, here and in the other editor open in this process; written to the
    // settings; the page shown kept.
    std::unique_ptr<juce::AudioProcessorEditor> other (q.createEditor());
    auto* o = dynamic_cast<GssAudioProcessorEditor*> (other.get());
    CHECK (o != nullptr);
    if (o == nullptr)
        return;
    // (what only the content knows is kept: B's track chosen, a layer chosen on FX)
    e->showSlot (GssAudioProcessor::slotB);
    e->showPage (4);
    settle (*e);
    e->spaceControlsForTests (true).select (gssui::SpaceSelection::Kind::layer, 2);
    CHECK (e->spaceControlsForTests (true).selection().kind == gssui::SpaceSelection::Kind::layer);
    settle (*e);
    e->switchTheme();
    settle (*e);
    settle (*o);
    CHECK (&gssui::theme() == &dark && gss::settings::get ("theme", "") == "dark" && e->pageShownForTests() == 4);
    CHECK (e->spaceControlsForTests (true).selection().kind == gssui::SpaceSelection::Kind::layer && e->spaceControlsForTests (true).selection().layer == 2
           && e->sampleViewOf (GssAudioProcessor::slotB).isVisible() == (e->spectrumShown() == GssAudioProcessor::slotB));
    CHECK (corner (*editor).getBrightness() < 0.2f && corner (*other).getBrightness() < 0.2f);
    e->showPage (0);
    settle (*e);
    readable (*editor, dark, "the dark look again");
    readable (*other, dark, "the other editor, dark");
    e->switchTheme();
    settle (*e);
    settle (*o);
    CHECK (&gssui::theme() == &light && corner (*other).getBrightness() > 0.8f);
    // (the tests after this one: in the dark look, as the settings' file says nothing)
    other = nullptr;
    editor = nullptr;
    file.deleteFile();
    gssui::useTheme (dark);
}

// The macros' links (2026-11-14, UI_PLAN decisions 8 and 9): a macro holds up to eight continuous
// parameters, each between two places in its range (the macro at 0 % and at 100 %). A parameter
// held is where its macro has it and nowhere else: what the engine reads follows the macro, the
// parameter's own value stays as it was and changes nothing until it is let go. Worked out in the
// engine (no parameter is changed through the host). One macro a parameter. Kept with the project,
// the macros' names too.
void testMacroLinks()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    auto& state = p.getState();
    // What a macro can hold: continuous ones; not what rebuilds the instrument, not a switch or a
    // choice, not the output's level nor the A/B mix (the simple mode's own two), not a macro.
    CHECK (p.macroCanHold ("shape") && p.macroCanHold ("filterCutoff") && p.macroCanHold ("layer3Volume") && p.macroCanHold ("spaceWidth"));
    CHECK (! p.macroCanHold ("layers") && ! p.macroCanHold ("layerMode") && ! p.macroCanHold ("snapSpeed") && ! p.macroCanHold ("limiter")
           && ! p.macroCanHold ("outputGain") && ! p.macroCanHold ("mixB") && ! p.macroCanHold ("macro1") && ! p.macroCanHold ("nothing"));

    auto* cutoff = state.getParameter ("filterCutoff");
    const float own = state.getRawParameterValue ("filterCutoff")->load();
    CHECK (std::abs (p.valueHeard ("filterCutoff") - own) < 1.0e-3f && p.macroHolding ("filterCutoff") == -1);
    // Macro 3 holds the cutoff from 20 % to 80 % of its travel.
    CHECK (p.linkMacro (2, "filterCutoff", 0.2f, 0.8f) && p.macroHolding ("filterCutoff") == 2 && p.macroLinksOf (2).size() == 1);
    const auto at = [&] (float place) { return cutoff->convertFrom0to1 (place); };
    const auto near = [] (float a, float b) { return std::abs (a - b) <= 1.0e-3f * std::max (1.0f, std::abs (b)); };
    setParameter (p, "macro3", 0.0f);
    CHECK (near (p.valueHeard ("filterCutoff"), at (0.2f)));
    setParameter (p, "macro3", 100.0f);
    CHECK (near (p.valueHeard ("filterCutoff"), at (0.8f)));
    setParameter (p, "macro3", 50.0f);
    CHECK (near (p.valueHeard ("filterCutoff"), at (0.5f)));
    // ... its own value as it was, and moving it changes nothing heard.
    CHECK (std::abs (state.getRawParameterValue ("filterCutoff")->load() - own) < 1.0e-3f);
    setParameter (p, "filterCutoff", 500.0f);
    CHECK (near (p.valueHeard ("filterCutoff"), at (0.5f)) && std::abs (state.getRawParameterValue ("filterCutoff")->load() - 500.0f) < 6.0f);
    // One macro a parameter; eight a macro; its two ends exchanged; let go.
    CHECK (! p.linkMacro (0, "filterCutoff", 0.0f, 1.0f) && p.macroHolding ("filterCutoff") == 2);
    CHECK (p.linkMacro (2, "filterCutoff", 0.1f, 0.9f) && p.macroLinksOf (2).size() == 1 && near (p.valueHeard ("filterCutoff"), at (0.5f)));  // (its range set again)
    const char* seven[] { "shape", "position", "speed", "spray", "density", "grainLength", "snap" };
    for (const char* id : seven)
        CHECK (p.linkMacro (2, id, 0.0f, 1.0f));
    CHECK (p.macroLinksOf (2).size() == 8 && ! p.linkMacro (2, "attack", 0.0f, 1.0f) && p.macroHolding ("attack") == -1 && p.linkMacro (3, "attack", 0.0f, 1.0f));
    setParameter (p, "macro3", 25.0f);
    CHECK (near (p.valueHeard ("filterCutoff"), at (0.3f)));
    p.swapMacroLink ("filterCutoff");
    CHECK (near (p.valueHeard ("filterCutoff"), at (0.7f)) && near (p.macroLinksOf (2).front().from, 0.9f) && p.macroLinksOf (2).front().id == "filterCutoff");
    for (const char* id : seven)
        p.unlinkMacro (id);
    CHECK (p.macroLinksOf (2).size() == 1 && near (p.valueHeard ("shape"), state.getRawParameterValue ("shape")->load()));

    // Heard: the filter a low pass, the cutoff held from the bottom to the top of its range; the
    // macro down, the sound is nearly gone; up, it is there.
    p.swapMacroLink ("filterCutoff");
    CHECK (p.linkMacro (2, "filterCutoff", 0.0f, 1.0f));
    setParameter (p, "filterType", 1.0f);
    double level[2] {};
    for (int i = 0; i < 2; ++i)
    {
        setParameter (p, "macro3", i == 0 ? 0.0f : 100.0f);
        Player player { p, {}, {} };
        player.run (120, { { 2, juce::MidiMessage::noteOn (1, 60, 1.0f) }, { 100, juce::MidiMessage::noteOff (1, 60) } });
        level[i] = player.rmsDb (static_cast<std::size_t> (40 * block), static_cast<std::size_t> (95 * block));
        player.run (200);
    }
    std::printf ("  macro links: the cutoff held by macro 3: the macro down %.1f dB, up %.1f dB\n", level[0], level[1]);
    CHECK (level[1] > -60.0 && level[1] - level[0] > 12.0);

    // The names; all of it kept with the project.
    CHECK (p.macroName (2) == "Macro 3");
    p.setMacroName (2, "Brightness");
    CHECK (p.macroName (2) == "Brightness" && p.macroName (0) == "Macro 1");
    juce::MemoryBlock saved;
    p.getStateInformation (saved);
    GssAudioProcessor q;
    prepare (q, rate);
    CHECK (q.macroLinksOf (2).empty() && q.macroName (2) == "Macro 3");
    q.setStateInformation (saved.getData(), static_cast<int> (saved.getSize()));
    const auto links = q.macroLinksOf (2);
    CHECK (links.size() == 1 && links.front().id == "filterCutoff" && near (links.front().from, 0.0f) && near (links.front().to, 1.0f) && q.macroHolding ("attack") == 3
           && q.macroName (2) == "Brightness");
    setParameter (q, "macro3", 50.0f);
    CHECK (near (q.valueHeard ("filterCutoff"), q.getState().getParameter ("filterCutoff")->convertFrom0to1 (0.5f)));
    // ... and in a preset: its links and names loaded with it; a preset without any lets go those of before.
    {
        const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_plugin_tests_macros");
        folder.deleteRecursively();
        folder.createDirectory();
        const auto withLinks = folder.getChildFile ("links.gsspreset"), without = folder.getChildFile ("none.gsspreset");
        juce::String error;
        GssAudioProcessor bare, into;
        prepare (bare, rate);
        prepare (into, rate);
        CHECK (q.savePreset (withLinks, false, error) && bare.savePreset (without, false, error));
        CHECK (into.loadPreset (withLinks, error) && into.macroHolding ("filterCutoff") == 2 && into.macroName (2) == "Brightness" && into.macroLinksOf (2).size() == 1);
        setParameter (into, "macro3", 50.0f);
        CHECK (near (into.valueHeard ("filterCutoff"), into.getState().getParameter ("filterCutoff")->convertFrom0to1 (0.5f)));
        CHECK (into.loadPreset (without, error) && into.macroHolding ("filterCutoff") == -1 && into.macroName (2) == "Macro 3");
        juce::MemoryBlock after;
        into.getStateInformation (after);
        GssAudioProcessor again;
        prepare (again, rate);
        again.setStateInformation (after.getData(), static_cast<int> (after.getSize()));
        CHECK (again.macroLinksOf (2).empty());
        folder.deleteRecursively();
    }
    // ... a project from before the links: none.
    GssAudioProcessor fresh, old;
    prepare (fresh, rate);
    prepare (old, rate);
    juce::MemoryBlock plain;
    fresh.getStateInformation (plain);
    CHECK (old.linkMacro (0, "shape", 0.0f, 1.0f));
    old.setStateInformation (plain.getData(), static_cast<int> (plain.getSize()));
    CHECK (old.macroHolding ("shape") == -1 && old.macroLinksOf (0).empty());
}

// The macros' links in the interface (2026-11-14, docs/art/macro_link.html; UI_PLAN decisions 9
// and 14). On MOD each macro has its name (clicked: changed) and a Link key. Linking: a lit band in
// the top bar; any control a macro can hold, turned, is held from the lowest to the highest place
// it was turned to. A control held: not turned by hand, drawn as held (its macro's number, its
// range, where the macro has it now, moving with the macro), its tip saying which macro. Under
// the macros the links of the one chosen: its two ends exchanged, let go.
void testMacroLinking()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    p.setEditorFolds (0x7f);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    const auto settle = [&] {
        for (int i = 0; i < 12; ++i)
            e->refreshNow();
    };
    const auto find = [&] (const juce::String& id) -> juce::Component* {
        juce::Component* found = nullptr;
        const std::function<void (juce::Component&)> walk = [&] (juce::Component& c) {
            for (auto* child : c.getChildren())
            {
                if (found == nullptr && child->getComponentID() == id)
                    found = child;
                walk (*child);
            }
        };
        walk (*editor);
        return found;
    };
    const auto shown = [&] (juce::Component* c) {
        if (c == nullptr)
            return false;
        for (; c != nullptr && c != editor.get(); c = c->getParentComponent())
            if (! c->isVisible())
                return false;
        return true;
    };
    e->showPage (2);
    settle();
    auto* link3 = dynamic_cast<juce::Button*> (find ("macroLink3"));
    auto* name3 = dynamic_cast<juce::Label*> (find ("macroName3"));
    auto* shape = dynamic_cast<juce::Slider*> (find ("shape"));
    auto* volume = dynamic_cast<juce::Slider*> (find ("layer2Volume"));
    CHECK (link3 != nullptr && name3 != nullptr && shape != nullptr && volume != nullptr && find ("macroLink8") != nullptr);
    if (link3 == nullptr || name3 == nullptr || shape == nullptr || volume == nullptr)
        return;
    CHECK (name3->getText() == "Macro 3" && e->linkingMacro() == -1 && ! shown (find ("linkBanner")));
    // Its name, changed.
    name3->setText ("Brightness", juce::sendNotificationSync);
    CHECK (p.macroName (2) == "Brightness");
    // Linking macro 3: the band; a knob and a table's cell turned.
    link3->triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    settle();
    CHECK (e->linkingMacro() == 2 && shown (find ("linkBanner")));
    e->linkGesture ("shape", { 0.5f, 0.2f, 0.7f, 0.6f });
    e->linkGesture ("layer2Volume", { 0.4f, 0.9f });
    e->linkGesture ("outputGain", { 0.1f, 0.9f });   // (not one a macro can hold)
    e->linkGesture ("speed", { 0.5f, 0.5f });        // (not turned: nothing)
    settle();
    const auto links = p.macroLinksOf (2);
    CHECK (links.size() == 2 && p.macroHolding ("outputGain") == -1 && p.macroHolding ("speed") == -1);
    if (links.size() != 2)
        return;
    CHECK (links[0].id == "shape" && std::abs (links[0].from - 0.2f) < 1.0e-4f && std::abs (links[0].to - 0.7f) < 1.0e-4f && std::abs (links[1].from - 0.4f) < 1.0e-4f);
    CHECK (e->linkBannerSaid().contains ("Brightness") && e->linkBannerSaid().contains ("2 / 8"));
    // ... while linking, its own can be turned again (their range set anew); done.
    CHECK (shape->isEnabled());
    e->linkGesture ("shape", { 0.3f, 0.8f });
    CHECK (p.macroLinksOf (2).size() == 2 && std::abs (p.macroLinksOf (2)[0].to - 0.8f) < 1.0e-4f);
    link3->triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    settle();
    CHECK (e->linkingMacro() == -1 && ! shown (find ("linkBanner")));
    // Held: not turned by hand; drawn as macro 3's, where the macro has it; its tip.
    setParameter (p, "macro3", 50.0f);
    settle();
    const float heldAt = static_cast<float> (static_cast<double> (shape->getProperties()["gssHeldAt"]));
    std::printf ("  macro linking: Shape held by macro %d, drawn at %.3f (its range %.2f to %.2f); its tip '%s'\n", static_cast<int> (shape->getProperties()["gssMacro"]), static_cast<double> (heldAt),
                 static_cast<double> (static_cast<double> (shape->getProperties()["gssFrom"])), static_cast<double> (static_cast<double> (shape->getProperties()["gssTo"])),
                 shape->getTooltip().toRawUTF8());
    CHECK (! shape->isEnabled() && ! volume->isEnabled() && static_cast<int> (shape->getProperties()["gssMacro"]) == 3 && std::abs (heldAt - 0.55f) < 0.01f
           && shape->getTooltip().contains ("Brightness") && volume->getTextFromValue (volume->getValue()) == "M3");
    setParameter (p, "macro3", 100.0f);
    settle();
    CHECK (std::abs (static_cast<float> (static_cast<double> (shape->getProperties()["gssHeldAt"])) - 0.8f) < 0.01f);
    // (a held knob is the software's to draw in both views: its picture changes with the macro)
    e->showPage (0);
    settle();
    const auto before = editor->createComponentSnapshot (editor->getLocalArea (shape, shape->getLocalBounds()), true, 1.0f);
    setParameter (p, "macro3", 0.0f);
    settle();
    const auto after = editor->createComponentSnapshot (editor->getLocalArea (shape, shape->getLocalBounds()), true, 1.0f);
    int changed = 0;
    for (int y = 0; y < before.getHeight(); ++y)
        for (int x = 0; x < before.getWidth(); ++x)
            changed += before.getPixelAt (x, y) != after.getPixelAt (x, y) ? 1 : 0;
    CHECK (changed > 4);
    // The chosen macro's links under the macros: exchanged, let go.
    e->showPage (2);
    settle();
    CHECK (e->linksListed() == 2 && shown (find ("linkSwap1")) && shown (find ("linkRemove2")));
    // (2026-11-18: a row a link, the second under the first, inside the window)
    if (find ("linkRemove1") != nullptr && find ("linkRemove2") != nullptr)
    {
        const auto row1 = editor->getLocalArea (find ("linkRemove1"), find ("linkRemove1")->getLocalBounds()), row2 = editor->getLocalArea (find ("linkRemove2"), find ("linkRemove2")->getLocalBounds());
        CHECK (row2.getRight() <= 1176 && row2.getX() == row1.getX() && row2.getY() == row1.getY() + 28 && row2.getBottom() <= 680 - 18);
    }
    if (auto* swap = dynamic_cast<juce::Button*> (find ("linkSwap1")))
        swap->triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    CHECK (std::abs (p.macroLinksOf (2)[0].from - 0.8f) < 1.0e-4f && std::abs (p.macroLinksOf (2)[0].to - 0.3f) < 1.0e-4f);
    settle();
    if (auto* remove = dynamic_cast<juce::Button*> (find ("linkRemove2")))
        remove->triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    settle();
    CHECK (p.macroLinksOf (2).size() == 1 && p.macroHolding ("layer2Volume") == -1 && volume->getTextFromValue (volume->getValue()) != "M3" && e->linksListed() == 1);
    // (2026-11-30) Whose links, from the box beside "Links of", without linking: macro 5's two, then
    // macro 1's none; each named with how many it holds; Link on a macro chooses it in the box.
    {
        CHECK (p.linkMacro (4, "attack", 0.0f, 0.6f) && p.linkMacro (4, "decay", 0.1f, 0.5f));
        settle();
        auto* box = dynamic_cast<juce::ComboBox*> (find ("linksMacro"));
        CHECK (box != nullptr && shown (box));
        if (box != nullptr)
        {
            CHECK (box->getNumItems() == gssmod::numMacros && box->getSelectedItemIndex() == 2 && box->getItemText (2).startsWith ("Brightness")
                   && box->getItemText (4).contains ("(2)") && box->getItemText (0).contains ("(0)"));
            box->setSelectedItemIndex (4, juce::sendNotificationSync);
            settle();
            CHECK (e->linksListed() == 2 && e->linkingMacro() == -1 && shown (find ("linkRemove2")));
            box->setSelectedItemIndex (0, juce::sendNotificationSync);
            settle();
            CHECK (e->linksListed() == 0 && e->linkingMacro() == -1);
            p.unlinkMacro ("attack");
            p.unlinkMacro ("decay");
            box->setSelectedItemIndex (2, juce::sendNotificationSync);
            settle();
            CHECK (e->linksListed() == 1);
        }
    }
    e->showPage (0);
    settle();
    CHECK (volume->isEnabled() && ! volume->getProperties().contains ("gssMacro"));
    // SPACE's and FX's controls: held too (their values where the macro has them, not turned by hand).
    e->showPage (3);
    settle();
    CHECK (p.linkMacro (2, "spaceWidth", 0.0f, 1.0f));
    setParameter (p, "macro3", 25.0f);
    settle();
    auto* width = dynamic_cast<gssui::Widget*> (e->spaceControlsForTests (false).controlForTests ("Width"));
    CHECK (width != nullptr);
    // (the widgets compare what they show 15 times a second: looked at until it says so, 2 s at most)
    for (int i = 0; i < 100 && width != nullptr && ! width->shownForTests().contains ("M3"); ++i)
    {
        juce::Thread::sleep (20);
        settle();
    }
    if (width != nullptr)
        CHECK (width->shownForTests().contains ("M3"));
    // A link's own control pressed again while linking, and the linking done before it is let
    // go: held again as it was (the engine too).
    e->setLinkingForTests (2);
    e->linkGesture ("spaceWidth", {});  // (pressed, not turned, released: as it was)
    setParameter (p, "macro3", 100.0f);
    const float full = p.valueHeard ("spaceWidth");
    e->beginLinkGestureForTests ("spaceWidth");
    e->setLinkingForTests (-1);
    setParameter (p, "macro3", 0.0f);
    CHECK (p.macroHolding ("spaceWidth") == 2 && std::abs (p.valueHeard ("spaceWidth") - full) > 1.0f);
}

// The presets of a part (2026-11-14, UI_PLAN decisions 10 and 11): SPACE, FX and the macros each
// kept alone as a file, without the sample; loaded, its part changes and nothing else does.
void testPartPresets()
{
    using Part = GssAudioProcessor::Part;
    // Which parameter is whose.
    CHECK (GssAudioProcessor::inPart (Part::space, "layer3Pan") && GssAudioProcessor::inPart (Part::space, "layer12MotionAmount") && GssAudioProcessor::inPart (Part::space, "attackDistance")
           && GssAudioProcessor::inPart (Part::space, "attackOwnPlace") && GssAudioProcessor::inPart (Part::space, "wholeMotion") && GssAudioProcessor::inPart (Part::space, "spaceWidth")
           && GssAudioProcessor::inPart (Part::space, "motionStagger"));
    CHECK (GssAudioProcessor::inPart (Part::fx, "layer3Stretch") && GssAudioProcessor::inPart (Part::fx, "layer16ZipMode") && GssAudioProcessor::inPart (Part::fx, "wholePrismWidth")
           && GssAudioProcessor::inPart (Part::fx, "wellDistance") && GssAudioProcessor::inPart (Part::fx, "glass2Size") && GssAudioProcessor::inPart (Part::fx, "fogOn")
           && GssAudioProcessor::inPart (Part::fx, "stringsDistance") && GssAudioProcessor::inPart (Part::fx, "glitchAttacks"));
    CHECK (GssAudioProcessor::inPart (Part::macros, "macro3") && ! GssAudioProcessor::inPart (Part::macros, "shape"));
    for (const char* id : { "shape", "attack", "layer3Volume", "layer3Mute", "layer3Offset", "outputGain", "mixB", "filterCutoff", "layers", "macro1" })
        CHECK (! GssAudioProcessor::inPart (Part::space, id) && ! GssAudioProcessor::inPart (Part::fx, id));
    CHECK (! GssAudioProcessor::inPart (Part::space, "wellDistance") && ! GssAudioProcessor::inPart (Part::space, "layer3Stretch") && ! GssAudioProcessor::inPart (Part::fx, "layer3Pan"));
    // (every parameter in one part at most; the three parts do not share any)
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    int inSpace = 0, inFx = 0, both = 0;
    for (auto* parameter : p.getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (parameter))
        {
            const bool s = GssAudioProcessor::inPart (Part::space, ranged->getParameterID()), f = GssAudioProcessor::inPart (Part::fx, ranged->getParameterID());
            inSpace += s ? 1 : 0;
            inFx += f ? 1 : 0;
            both += (s && f) || ((s || f) && GssAudioProcessor::inPart (Part::macros, ranged->getParameterID())) ? 1 : 0;
        }
    std::printf ("  part presets: %d parameters in SPACE, %d in FX\n", inSpace, inFx);
    CHECK (inSpace > 100 && inFx > 300 && both == 0);

    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_plugin_tests_parts");
    folder.deleteRecursively();
    folder.createDirectory();
    const auto raw = [&] (const char* id) { return p.getState().getRawParameterValue (id)->load(); };
    const auto near = [] (float a, float b) { return std::abs (a - b) < 0.05f; };
    juce::String error;
    // SPACE: saved, changed, loaded: as saved; nothing else touched.
    setParameter (p, "layer2Pan", 40.0f);
    setParameter (p, "layer2Motion", 2.0f);
    setParameter (p, "spaceWidth", 150.0f);
    const auto spaceFile = folder.getChildFile (juce::String ("wide") + GssAudioProcessor::partExtension (Part::space));
    CHECK (p.savePart (Part::space, spaceFile, error) && spaceFile.existsAsFile());
    const juce::String written = spaceFile.loadFileAsString();
    CHECK (written.contains ("layer2Pan") && written.contains ("spaceWidth") && ! written.contains ("layer2Stretch") && ! written.contains ("\"shape\"") && ! written.contains ("wellOn"));
    setParameter (p, "layer2Pan", -70.0f);
    setParameter (p, "layer2Motion", 0.0f);
    setParameter (p, "spaceWidth", 20.0f);
    setParameter (p, "layer2Stretch", 77.0f);
    setParameter (p, "shape", 0.9f);
    setParameter (p, "wellOn", 1.0f);
    CHECK (p.loadPart (Part::space, spaceFile, error));
    CHECK (near (raw ("layer2Pan"), 40.0f) && near (raw ("layer2Motion"), 2.0f) && near (raw ("spaceWidth"), 150.0f));
    CHECK (near (raw ("layer2Stretch"), 77.0f) && near (raw ("shape"), 0.9f) && raw ("wellOn") > 0.5f);
    // FX: the same; SPACE as it is. A file of another part is refused.
    const auto fxFile = folder.getChildFile (juce::String ("stretched") + GssAudioProcessor::partExtension (Part::fx));
    CHECK (p.savePart (Part::fx, fxFile, error));
    setParameter (p, "layer2Stretch", -20.0f);
    setParameter (p, "wellOn", 0.0f);
    setParameter (p, "layer2Pan", 5.0f);
    CHECK (p.loadPart (Part::fx, fxFile, error) && near (raw ("layer2Stretch"), 77.0f) && raw ("wellOn") > 0.5f && near (raw ("layer2Pan"), 5.0f));
    CHECK (! p.loadPart (Part::space, fxFile, error) && error.contains ("SPACE") && near (raw ("layer2Pan"), 5.0f));
    CHECK (! p.loadPart (Part::fx, folder.getChildFile ("missing.tynpart"), error));
    // The macros: their names, what they hold and where they stand; a held parameter of another
    // part loaded: still where its macro has it.
    p.setMacroName (0, "Space");
    CHECK (p.linkMacro (0, "layer2Pan", 0.0f, 1.0f) && p.linkMacro (0, "filterCutoff", 0.2f, 0.8f));
    setParameter (p, "macro1", 30.0f);
    const auto macroFile = folder.getChildFile (juce::String ("space macro") + GssAudioProcessor::partExtension (Part::macros));
    CHECK (p.savePart (Part::macros, macroFile, error));
    const float heldPan = p.valueHeard ("layer2Pan");
    CHECK (p.loadPart (Part::space, spaceFile, error) && near (p.valueHeard ("layer2Pan"), heldPan) && near (raw ("layer2Pan"), 40.0f));
    p.unlinkMacro ("layer2Pan");
    p.unlinkMacro ("filterCutoff");
    p.setMacroName (0, "");
    setParameter (p, "macro1", 0.0f);
    setParameter (p, "shape", 0.4f);
    CHECK (p.macroLinksOf (0).empty() && p.loadPart (Part::macros, macroFile, error));
    CHECK (p.macroLinksOf (0).size() == 2 && p.macroName (0) == "Space" && near (raw ("macro1"), 30.0f) && near (raw ("shape"), 0.4f) && p.macroHolding ("filterCutoff") == 0);
    // The files of a part, by name.
    CHECK (GssAudioProcessor::partFolder (Part::space).getFileName() == "Space" && GssAudioProcessor::partFolder (Part::fx).getFileName() == "FX"
           && GssAudioProcessor::partFolder (Part::macros).getFileName() == "Macros" && GssAudioProcessor::partFolder (Part::fx).getParentDirectory() == GssAudioProcessor::presetRoot());
    folder.deleteRecursively();
}

// A macro's home (2026-11-18, the user: a macro double-clicked went to 0, not to where the preset
// has it). Where the last preset left each macro (a whole preset loaded or saved, a macro preset,
// the starter set) is its home: kept with the project, and where a double click on any of its
// knobs sends it. Nothing loaded yet, or a project from before: 0, as it was.
void testMacroHome()
{
    const double rate = 48000.0;
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_plugin_tests_macro_home");
    folder.deleteRecursively();
    folder.createDirectory();
    const auto near = [] (float a, float b) { return std::abs (a - b) < 2.0e-3f; };
    juce::String error;
    GssAudioProcessor p;
    prepare (p, rate);
    const auto raw = [&] (const char* id) { return p.getState().getRawParameterValue (id)->load(); };
    for (int m = 0; m < 8; ++m)
        CHECK (near (p.macroHome (m), 0.0f));
    const int version0 = p.macroHomesVersion();
    // Turned by hand: its home stays.
    setParameter (p, "macro3", 40.0f);
    CHECK (near (p.macroHome (2), 0.0f) && p.macroHomesVersion() == version0);
    // A whole preset saved: what is here is that preset, the macros are at home.
    const auto presetFile = folder.getChildFile (juce::String ("home") + GssAudioProcessor::presetExtension);
    CHECK (p.savePreset (presetFile, false, error));
    CHECK (near (p.macroHome (2), 0.4f) && near (p.macroHome (0), 0.0f) && p.macroHomesVersion() != version0);
    // ... loaded: each macro where the preset has it, and that its home.
    setParameter (p, "macro3", 80.0f);
    setParameter (p, "macro1", 25.0f);
    CHECK (near (p.macroHome (2), 0.4f));
    const int version1 = p.macroHomesVersion();
    CHECK (p.loadPreset (presetFile, error));
    CHECK (near (raw ("macro3"), 40.0f) && near (raw ("macro1"), 0.0f) && near (p.macroHome (2), 0.4f) && near (p.macroHome (0), 0.0f));
    CHECK (p.macroHomesVersion() != version1);
    // Kept with the project: turned away from home, saved, opened in another.
    setParameter (p, "macro3", 90.0f);
    juce::MemoryBlock project;
    p.getStateInformation (project);
    {
        GssAudioProcessor q;
        prepare (q, rate);
        const int before = q.macroHomesVersion();
        q.setStateInformation (project.getData(), static_cast<int> (project.getSize()));
        CHECK (near (q.getState().getRawParameterValue ("macro3")->load(), 90.0f) && near (q.macroHome (2), 0.4f) && q.macroHomesVersion() != before);
        // A project from before (none kept): 0.
        GssAudioProcessor fresh;
        prepare (fresh, rate);
        juce::MemoryBlock old;
        fresh.getStateInformation (old);
        q.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
        CHECK (near (q.macroHome (2), 0.0f));
    }
    // A macro preset: saved, loaded.
    setParameter (p, "macro5", 70.0f);
    const auto macroFile = folder.getChildFile (juce::String ("five") + GssAudioProcessor::partExtension (GssAudioProcessor::Part::macros));
    CHECK (p.savePart (GssAudioProcessor::Part::macros, macroFile, error));
    CHECK (near (p.macroHome (4), 0.7f) && near (p.macroHome (2), 0.9f));
    setParameter (p, "macro5", 10.0f);
    setParameter (p, "macro3", 15.0f);
    CHECK (p.loadPart (GssAudioProcessor::Part::macros, macroFile, error));
    CHECK (near (raw ("macro5"), 70.0f) && near (p.macroHome (4), 0.7f) && near (raw ("macro3"), 90.0f) && near (p.macroHome (2), 0.9f));
    // ... a SPACE preset: not the macros' business.
    const auto spaceFile = folder.getChildFile (juce::String ("space") + GssAudioProcessor::partExtension (GssAudioProcessor::Part::space));
    setParameter (p, "macro5", 33.0f);
    CHECK (p.savePart (GssAudioProcessor::Part::space, spaceFile, error) && p.loadPart (GssAudioProcessor::Part::space, spaceFile, error));
    CHECK (near (p.macroHome (4), 0.7f) && near (raw ("macro5"), 33.0f));
    // ... the macros cleared (their names and links: they stay where they stand): nor that.
    const int version2 = p.macroHomesVersion();
    p.clearMacros();
    CHECK (near (p.macroHome (4), 0.7f) && near (p.macroHome (2), 0.9f) && p.macroHomesVersion() == version2);
    // The starter set: each macro where its control stands, and that its home.
    {
        GssAudioProcessor s;
        prepare (s, rate);
        setParameter (s, "shape", 0.3f);
        CHECK (s.applyStarterMacros (true));
        for (int m = 0; m < 8; ++m)
            CHECK (near (s.macroHome (m), s.getState().getParameter ("macro" + juce::String (m + 1))->getValue()));
        CHECK (s.macroHome (1) > 0.05f);
        // (the first window's own: once, a new instance in the simple mode)
        GssAudioProcessor first;
        prepare (first, rate);
        setParameter (first, "density", 4.0f);
        CHECK (first.applyStarterMacros() && first.macroHome (2) > 0.0f
               && near (first.macroHome (2), first.getState().getParameter ("macro3")->getValue()));
    }

    // The interface: every knob of a macro (MOD's, MAIN's, the Try fader while linking) goes home
    // when it is double-clicked.
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    struct Back
    {
        ~Back() { gss::settings::file().deleteFile(); }   // (the mode last used: written by setMode below)
    } back;
    p.setEditorMode (0);
    p.setEditorFolds (0x7f);
    CHECK (p.loadPreset (presetFile, error));   // (macro 3's home 40 %, the others' 0)
    setParameter (p, "macro3", 75.0f);
    setParameter (p, "macro2", 60.0f);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    const auto settle = [&] {
        for (int i = 0; i < 12; ++i)
            e->refreshNow();
    };
    // (a macro's knobs: MOD's or the simple mode's "macro3", MAIN's "mainMacro3")
    const auto knobsOf = [&] (const juce::String& id) {
        std::vector<juce::Slider*> found;
        const juce::String mains = "mainM" + id.substring (1);
        const std::function<void (juce::Component&)> walk = [&] (juce::Component& c) {
            for (auto* child : c.getChildren())
            {
                if (auto* s = dynamic_cast<juce::Slider*> (child); s != nullptr && (s->getComponentID() == id || s->getComponentID() == mains))
                    found.push_back (s);
                walk (*child);
            }
        };
        walk (*editor);
        return found;
    };
    const auto doubleClick = [] (juce::Slider& s) {
        const auto now = juce::Time::getCurrentTime();
        const juce::MouseEvent click (juce::Desktop::getInstance().getMainMouseSource(), { 4.0f, 4.0f }, juce::ModifierKeys(), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &s, &s, now, { 4.0f, 4.0f }, now, 2, false);
        s.mouseDoubleClick (click);
    };
    settle();
    const auto threes = knobsOf ("macro3"), twos = knobsOf ("macro2");
    CHECK (threes.size() >= 1 && twos.size() >= 1);   // (2026-11-25: the bar's, under every page)
    for (auto* s : threes)
        CHECK (s->isDoubleClickReturnEnabled() && std::abs (s->getDoubleClickReturnValue() - 40.0) < 0.2);
    for (auto* s : twos)
        CHECK (std::abs (s->getDoubleClickReturnValue()) < 0.2);
    if (threes.size() >= 1 && twos.size() >= 1)
    {
        doubleClick (*threes.front());
        CHECK (near (raw ("macro3"), 40.0f));
        setParameter (p, "macro3", 5.0f);
        doubleClick (*threes.back());
        CHECK (near (raw ("macro3"), 40.0f));
        doubleClick (*twos.front());
        CHECK (near (raw ("macro2"), 0.0f));
        // Turned by hand: its home, and where a double click sends it, stay.
        setParameter (p, "macro3", 66.0f);
        settle();
        for (auto* s : knobsOf ("macro3"))
            CHECK (std::abs (s->getDoubleClickReturnValue() - 40.0) < 0.2);
        doubleClick (*threes.front());
        CHECK (near (raw ("macro3"), 40.0f));
    }
    // Another preset's while the window is open: the knobs follow.
    setParameter (p, "macro2", 22.0f);
    const auto second = folder.getChildFile (juce::String ("second") + GssAudioProcessor::presetExtension);
    CHECK (p.savePreset (second, false, error));
    settle();
    for (auto* s : knobsOf ("macro2"))
        CHECK (std::abs (s->getDoubleClickReturnValue() - 22.0) < 0.2);
    // The Try fader of the linking band (made anew with each linking): the macro's own home, each
    // time: macro 3's, again, macro 2's, and macro 3's asked for while it is the one being linked.
    e->showPage (2);
    settle();
    const auto button = [&] (const juce::String& id) {
        juce::Button* found = nullptr;
        const std::function<void (juce::Component&)> walk = [&] (juce::Component& c) {
            for (auto* child : c.getChildren())
            {
                if (found == nullptr && child->getComponentID() == id)
                    found = dynamic_cast<juce::Button*> (child);
                walk (*child);
            }
        };
        walk (*editor);
        return found;
    };
    const auto tryHome = [&] {
        double home = -1.0;
        int sliders = 0;
        const std::function<void (juce::Component&)> walk = [&] (juce::Component& c) {
            for (auto* child : c.getChildren())
            {
                if (auto* s = dynamic_cast<juce::Slider*> (child); s != nullptr && c.getComponentID() == "linkBanner")
                {
                    ++sliders;
                    home = s->getDoubleClickReturnValue();
                }
                walk (*child);
            }
        };
        walk (*editor);
        return sliders == 1 ? home : -1.0;
    };
    auto* link3 = button ("macroLink3");
    auto* link2 = button ("macroLink2");
    CHECK (link3 != nullptr && link2 != nullptr);
    if (link3 != nullptr && link2 != nullptr)
    {
        const auto press = [&] (juce::Button& b) {
            b.triggerClick();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            settle();
        };
        press (*link3);
        CHECK (e->linkingMacro() == 2 && std::abs (tryHome() - 40.0) < 0.2);
        press (*link3);  // (done)
        CHECK (e->linkingMacro() == -1);
        press (*link3);
        CHECK (e->linkingMacro() == 2 && std::abs (tryHome() - 40.0) < 0.2);
        press (*link2);  // (from one macro straight to another)
        CHECK (e->linkingMacro() == 1 && std::abs (tryHome() - 22.0) < 0.2);
        press (*link2);
        CHECK (e->linkingMacro() == -1);
    }
    // The simple mode's knobs too (the interface made again).
    e->setMode (true);
    settle();
    const auto simple = knobsOf ("macro3");
    CHECK (! simple.empty());
    for (auto* s : simple)
        CHECK (std::abs (s->getDoubleClickReturnValue() - 40.0) < 0.2);
    editor.reset();
    folder.deleteRecursively();
}

// The simple mode (2026-11-14, docs/art/simple_dome.html; UI_PLAN decisions 5-7, 12, 13, 15, 22-26): a
// smaller window with the two tracks, three pickers and the eight macros as large knobs on an arc
// over the room's light. The very first editor opens in it; later ones in the mode last used, a
// project in its own. With nothing held yet the macros get the starter set, each holding one
// control where it is: nothing heard changes. The pickers step through the built-in SPACE scenes,
// sounds and macro sets, then the user's saved ones.
void testSimpleMode()
{
    struct Back
    {
        ~Back()
        {
            GssAudioProcessorEditor::firstModeSimple = false;
            gss::settings::file().deleteFile();
        }
    } back;
    gss::settings::file().deleteFile();
    GssAudioProcessorEditor::firstModeSimple = true;
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    setParameter (p, "shape", 0.3f);
    setParameter (p, "spray", 0.4f);
    const char* held[] { "position", "shape", "density", "spray", "snap", "speed", "grainLength", "release" };
    std::array<float, 8> before {};
    for (std::size_t i = 0; i < 8; ++i)
        before[i] = p.valueHeard (held[i]);
    CHECK (p.getEditorMode() == -1 && p.macroLinksOf (0).empty());

    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    const auto settle = [&] {
        for (int i = 0; i < 12; ++i)
            e->refreshNow();
    };
    const auto find = [&] (const juce::String& id) -> juce::Component* {
        juce::Component* found = nullptr;
        const std::function<void (juce::Component&)> walk = [&] (juce::Component& c) {
            for (auto* child : c.getChildren())
            {
                if (found == nullptr && child->getComponentID() == id)
                    found = child;
                walk (*child);
            }
        };
        walk (*editor);
        return found;
    };
    const auto shown = [&] (juce::Component* c) {
        if (c == nullptr)
            return false;
        for (; c != nullptr && c != editor.get(); c = c->getParentComponent())
            if (! c->isVisible())
                return false;
        return true;
    };
    const auto place = [&] (juce::Component* c) { return editor->getLocalArea (c, c->getLocalBounds()).toFloat() * (static_cast<float> (e->designWidth()) / static_cast<float> (editor->getWidth())); };
    settle();
    // The very first: simple, its own size; the tracks, the pickers, the eight knobs on their arc; no page.
    CHECK (e->simpleMode() && e->designWidth() == 900 && e->designHeight() == 520
           && std::abs (static_cast<double> (editor->getWidth()) / editor->getHeight() - 900.0 / 520.0) < 0.01);
    CHECK (shown (&e->trackStrip (0)) && shown (&e->trackStrip (1)) && shown (find ("pickNextSpace")) && shown (find ("pickNextFX")) && shown (find ("pickNextMacros"))
           && shown (find ("modePro")) && ! shown (find ("macroLink1")) && ! shown (find ("shape")) && shown (&e->spaceView()) && e->spaceView().isBare());
    bool arc = true;
    for (int k = 1; k <= 8; ++k)
    {
        auto* knob = find ("macro" + juce::String (k));
        CHECK (shown (knob));
        if (knob == nullptr)
            return;
        const auto at = place (knob);
        const float u = (static_cast<float> (k - 1) - 3.5f) / 3.5f;
        arc = arc && std::abs (at.getCentreX() - (102.0f + 99.4f * static_cast<float> (k - 1))) < 2.0f && at.getY() > 300.0f && at.getBottom() <= 520.0f
              && std::abs ((at.getY() + 34.0f) - (428.0f - 58.0f * u * u)) < 3.0f;
    }
    CHECK (arc);
    // The starter macros: named, each holding one control where it was: nothing heard has changed.
    bool same = true, all = true;
    for (std::size_t i = 0; i < 8; ++i)
    {
        same = same && std::abs (p.valueHeard (held[i]) - before[i]) <= 1.0e-3f * std::max (1.0f, std::abs (before[i]));
        all = all && p.macroHolding (held[i]) == static_cast<int> (i);
    }
    CHECK (same && all && p.macroName (1) == "Shape" && p.macroName (7) == "Release");
    if (auto* name = dynamic_cast<juce::Label*> (find ("macroName2")))
        CHECK (name->getText() == "Shape" && ! name->isEditable());
    // ... the knob moves what it holds.
    setParameter (p, "macro2", 80.0f);
    CHECK (std::abs (p.valueHeard ("shape") - 0.8f) < 0.01f);
    // (what it writes: readable, as the rest)
    gssui::smallestTypeAsked (true);
    const auto picture = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
    CHECK (picture.isValid() && gssui::smallestTypeAsked() >= 11.49f);
    // The pickers: a SPACE scene, a sound, the macros' starter set again.
    const auto partNow = [&] (GssAudioProcessor::Part part) {
        std::vector<float> values;
        for (auto* parameter : p.getParameters())
            if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (parameter); ranged != nullptr && GssAudioProcessor::inPart (part, ranged->getParameterID()))
                values.push_back (ranged->getValue());
        return values;
    };
    const auto spaceBefore = partNow (GssAudioProcessor::Part::space), fxBefore = partNow (GssAudioProcessor::Part::fx);
    const juce::String scene = e->stepPickerForTests (0, 1), second = e->stepPickerForTests (0, 1);
    const auto spaceAfter = partNow (GssAudioProcessor::Part::space), fxMid = partNow (GssAudioProcessor::Part::fx);
    const juce::String sound = e->stepPickerForTests (1, -1);
    CHECK (scene.isNotEmpty() && second.isNotEmpty() && scene != second && sound.isNotEmpty());
    CHECK (spaceAfter != spaceBefore && fxMid == fxBefore && partNow (GssAudioProcessor::Part::fx) != fxBefore && partNow (GssAudioProcessor::Part::space) == spaceAfter);
    // ... the macros' starter set asked for again, over the user's own link: what is heard stays.
    for (const char* id : held)
        p.unlinkMacro (id);
    CHECK (p.linkMacro (4, "shape", 0.2f, 0.6f));
    setParameter (p, "macro5", 50.0f);
    settle();
    CHECK (std::abs (p.valueHeard ("shape") - 0.4f) < 0.01f);
    CHECK (e->stepPickerForTests (2, 1) == "Starter" && p.macroHolding ("shape") == 1 && std::abs (p.valueHeard ("shape") - 0.4f) < 0.01f);
    // To the full mode: the full size, its pages; said in the settings and kept by the project.
    e->setMode (false);
    settle();
    CHECK (! e->simpleMode() && e->designWidth() == 1200 && std::abs (static_cast<double> (editor->getWidth()) / editor->getHeight() - 1200.0 / 740.0) < 0.01
           && gss::settings::get ("mode", "") == "pro" && p.getEditorMode() == 0 && ! shown (find ("pickNextSpace")) && shown (find ("shape")) && ! e->spaceView().isBare());
    // (the full mode shows what the starter set holds as held)
    if (auto* shape = find ("shape"))
        CHECK (static_cast<int> (shape->getProperties()["gssMacro"]) == 2);
    e->setMode (true);
    settle();
    CHECK (e->simpleMode() && gss::settings::get ("mode", "") == "simple" && p.getEditorMode() == 1 && shown (find ("pickNextSpace")));
    // Another instance: opens in the mode last used (simple); a project that was in the full mode, in that.
    juce::MemoryBlock saved;
    e->setMode (false);
    p.getStateInformation (saved);
    e->setMode (true);
    GssAudioProcessor q, r;
    prepare (q, rate);
    prepare (r, rate);
    std::unique_ptr<juce::AudioProcessorEditor> other (q.createEditor());
    CHECK (dynamic_cast<GssAudioProcessorEditor*> (other.get())->simpleMode());
    r.setStateInformation (saved.getData(), static_cast<int> (saved.getSize()));
    std::unique_ptr<juce::AudioProcessorEditor> third (r.createEditor());
    CHECK (! dynamic_cast<GssAudioProcessorEditor*> (third.get())->simpleMode() && r.getEditorMode() == 0);
    // The starter set is given once: let go of in the full mode, it does not come back by itself.
    for (const char* id : held)
        r.unlinkMacro (id);
    dynamic_cast<GssAudioProcessorEditor*> (third.get())->setMode (true);
    CHECK (r.macroHolding ("shape") == -1);
    // A project from before the macros' links, opened in the simple mode: nothing taken from it (its
    // automation of those controls is still heard); a line says how to give the knobs a set.
    GssAudioProcessor fresh, old;
    prepare (fresh, rate);
    prepare (old, rate);
    juce::MemoryBlock plain;
    fresh.getStateInformation (plain);
    old.setStateInformation (plain.getData(), static_cast<int> (plain.getSize()));
    std::unique_ptr<juce::AudioProcessorEditor> oldEditor (old.createEditor());
    auto* oe = dynamic_cast<GssAudioProcessorEditor*> (oldEditor.get());
    for (int i = 0; i < 12; ++i)
        oe->refreshNow();
    bool none = oe->simpleMode();
    for (const char* id : held)
        none = none && old.macroHolding (id) == -1;
    auto* hint = oldEditor->findChildWithID ("simpleHint");
    juce::Component* deep = nullptr;
    const std::function<void (juce::Component&)> walk = [&] (juce::Component& c) {
        for (auto* child : c.getChildren())
        {
            if (child->getComponentID() == "simpleHint")
                deep = child;
            walk (*child);
        }
    };
    walk (*oldEditor);
    juce::ignoreUnused (hint);
    CHECK (none && deep != nullptr && deep->isVisible());
    CHECK (oe->stepPickerForTests (2, 1) == "Starter" && old.macroHolding ("shape") == 1);
    for (int i = 0; i < 12; ++i)
        oe->refreshNow();
    CHECK (deep != nullptr && ! deep->isVisible());
}

// The user's test of 2026-11-14, what tests can hold on to:
// - the room's light (the simple mode's picture too) with the mix all on B: B's grains light it too;
// - a scene picked in the simple mode fans the layers across the room by the layers the sample has
//   (it took sixteen, and six layers all stood on the left);
// - MAIN has the macros in a row at its foot (a section of its own); the tracks keep their two
//   strips whichever sections are open: opening one that leaves no room folds the one opened
//   longest ago.
// Changing pages (2026-11-14, the user's: "why an animation from MAIN to SPACE?"): at once, with the
// editor on the screen too: nothing of the page before left fading. The sections' folding keeps its
// motion (that one shows where things go).
void testPagesAtOnce()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    juce::DocumentWindow window ("gss pages test", juce::Colours::black, 0);
    window.setUsingNativeTitleBar (true);
    window.setContentNonOwned (editor.get(), true);
    window.setVisible (true);
    CHECK (editor->isShowing());
    for (int i = 0; i < 12; ++i)
        e->refreshNow();
    bool atOnce = true;
    for (const int page : { 3, 0, 4, 2, 3, 4, 0 })  // (2026-11-30: no VOICE page)
    {
        e->showPage (page);
        atOnce = atOnce && e->pageShownForTests() == page && e->pageSettledForTests();
    }
    CHECK (atOnce);
    // A fold toggled on the screen: on its way a frame later, not there yet; there in the end.
    CHECK (e->foldSettledForTests (0));
    e->toggleFoldForTests (0);
    e->refreshNow();
    CHECK (! e->foldSettledForTests (0));
    const double until = juce::Time::getMillisecondCounterHiRes() + 3000.0;
    while (! e->foldSettledForTests (0) && juce::Time::getMillisecondCounterHiRes() < until)
    {
        juce::Thread::sleep (20);
        e->refreshNow();
    }
    CHECK (e->foldSettledForTests (0));
    window.setVisible (false);
    window.clearContentComponent();
}

// The window on a small screen (2026-11-16: the macOS machine's screen is small, the editor opened
// at 81 % there and every test that measures the layout failed): the rule by its numbers; and the
// tests' own editors open at the design's size whatever the screen (fitsToScreen off, main()).
void testEditorFitsScreen()
{
    const auto fits = [] (float wanted, int sw, int sh) { return GssAudioProcessorEditor::scaleThatFits (wanted, 1200, 680, static_cast<float> (sw), static_cast<float> (sh)); };
    // Room enough: as asked. A screen 1024 wide: 95 % of its width. A low one: 90 % of its height.
    CHECK (fits (1.0f, 1920, 1040) == 1.0f && std::abs (fits (1.0f, 1024, 743) - 1024.0f * 0.95f / 1200.0f) < 1.0e-6f
           && std::abs (fits (1.0f, 1920, 600) - 600.0f * 0.9f / 680.0f) < 1.0e-6f);
    // Asked larger than fits: what fits. Never under 0.6 nor over 2.
    CHECK (std::abs (fits (2.0f, 1920, 1040) - 1040.0f * 0.9f / 680.0f) < 1.0e-6f && fits (1.0f, 320, 240) == 0.6f && fits (5.0f, 10000, 10000) == 2.0f);
    // The simple mode's window on the same small screen: it fits whole.
    CHECK (GssAudioProcessorEditor::scaleThatFits (1.0f, 900, 520, 1024.0f, 743.0f) == 1.0f);

    GssAudioProcessor p;
    prepare (p, 48000.0);
    CHECK (! GssAudioProcessorEditor::fitsToScreen);
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
        CHECK (editor != nullptr && editor->getWidth() == 1200 && editor->getHeight() == 740);
    }
    // With the screen counted: never larger than the screen allows (where there is a screen).
    struct Back
    {
        ~Back() { GssAudioProcessorEditor::fitsToScreen = false; }
    } back;
    GssAudioProcessorEditor::fitsToScreen = true;
    GssAudioProcessor q;
    prepare (q, 48000.0);
    std::unique_ptr<juce::AudioProcessorEditor> fitted (q.createEditor());
    CHECK (fitted != nullptr);
    if (const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay(); display != nullptr && fitted != nullptr)
    {
        const float scale = GssAudioProcessorEditor::scaleThatFits (1.0f, 1200, 680, display->userBounds.getWidth(), display->userBounds.getHeight());
        std::printf ("  editor on this screen (%.0f x %.0f usable): opens at %d x %d (%.0f %%)\n", static_cast<double> (display->userBounds.getWidth()), static_cast<double> (display->userBounds.getHeight()), fitted->getWidth(),
                     fitted->getHeight(), static_cast<double> (scale) * 100.0);
        CHECK (fitted->getWidth() == juce::roundToInt (1200.0f * scale) && fitted->getHeight() == juce::roundToInt (740.0f * scale));
    }
}

// The helper threads and the host's audio workgroup (2026-11-17, macOS: threads that work to the
// audio thread's deadline tell the system so by joining its workgroup; a host gives it to an AU
// and to the application, and may change it or take it away while the plug-in runs). Every
// helper follows what the host said last, whenever it said it; on macOS, with a real workgroup,
// they are in it, and out of it again when it is taken away or the helpers end.
void testHelpersWorkgroup()
{
    GssAudioProcessor p;
    // (A helper with nothing to do looks when it is woken; one wake-up may be taken by another
    // helper, hence woken again until all have looked.)
    const auto settles = [&p] (int members, int joined) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds (5);
        for (;;)
        {
            if (p.helperMembersForTests() == members && p.helpersUpToDateForTests() == members && p.helpersInWorkgroup() == joined)
                return true;
            if (std::chrono::steady_clock::now() > until)
                return false;
            p.wakeHelpersForTests();
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        }
    };
    CHECK (p.helperMembersForTests() == 0 && p.helpersInWorkgroup() == 0);
    prepare (p, 48000.0);
    const int helpers = p.helperThreadsForTests();
    CHECK (helpers >= 1 && helpers <= 4);
    CHECK (settles (helpers, 0));  // each helper has its place (as its thread starts); no workgroup yet: each knows there is none
    // A host that says "none" where there is none: no news, nobody has to look again.
    p.audioWorkgroupContextChanged (juce::AudioWorkgroup {});
    CHECK (p.helpersUpToDateForTests() == helpers && p.helpersInWorkgroup() == 0 && p.helperMovesForTests() == 0);
#if JUCE_MAC
    const int plain = gssTestJoinPlain();
    std::printf ("  (a thread that is not real-time joining a workgroup: %s, errno %d)\n", plain == 0 ? "joined" : "refused", plain);
    // (Each in a scope of its own further down: the helpers must hold what they are in themselves.)
    juce::AudioWorkgroup real = gssTestWorkgroup();
    CHECK (static_cast<bool> (real));
    if (real)
    {
        // The host's workgroup arrives while the helpers sleep: the processor wakes them (nobody
        // else does here), and then all of them are in it, as real-time threads.
        p.audioWorkgroupContextChanged (real);
        const auto wokenUntil = std::chrono::steady_clock::now() + std::chrono::seconds (5);
        while (p.helpersUpToDateForTests() == 0 && std::chrono::steady_clock::now() < wokenUntil)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        CHECK (p.helpersUpToDateForTests() >= 1);
        const bool in = settles (helpers, helpers);
        std::printf ("  (helpers in the workgroup: %d of %d; made real-time: %d; the system's advice for it: %d threads at most)\n", p.helpersInWorkgroup(), helpers,
                     p.helpersRealtimeForTests(), static_cast<int> (real.getMaxParallelThreadCount()));
        CHECK (in);
        CHECK (p.helpersRealtimeForTests() == helpers && p.helperMovesForTests() == helpers);
        // The same one again: no news, nobody moves.
        p.audioWorkgroupContextChanged (real);
        CHECK (p.helpersUpToDateForTests() == helpers && p.helperMovesForTests() == helpers);
        // Another one, and the host lets go of the first at once: the helpers, which hold it
        // themselves until they have left it, move over.
        {
            juce::AudioWorkgroup other = gssTestWorkgroup();
            CHECK (static_cast<bool> (other) && other != real);
            p.audioWorkgroupContextChanged (other);
            real.reset();
            CHECK (settles (helpers, helpers) && p.helperMovesForTests() == 2 * helpers);
            // With the helpers in it, as real-time threads: a sample plays as it does without.
            p.loadSampleForTests (testSample (48000.0), 48000.0, "test tones");
            CHECK (waitForBuilds (p, 1));
            Player play { p, {}, {} };
            play.run (48000 / block, { { 0, on (60) }, { 20, on (64) }, { 40, on (67) }, { 60, off (60) }, { 80, on (72) } });
            const double level = play.rmsDb (static_cast<std::size_t> (0.1 * 48000.0), static_cast<std::size_t> (0.9 * 48000.0));
            const auto stats = p.engineStatsForTests();
            std::printf ("  (played with the helpers in the workgroup: %.1f dBFS; fills on the helpers: %d)\n", level, stats.fills);
            CHECK (level > -40.0 && play.finite());
            CHECK (settles (helpers, helpers));
            // None, while it plays on: they leave (and the workgroup, held by nobody now, goes).
            p.audioWorkgroupContextChanged (juce::AudioWorkgroup {});
        }
        CHECK (settles (helpers, 0) && p.helperMovesForTests() == 3 * helpers);
        // In one while the helpers end (the host stops the plug-in) and the host has let go of
        // it: each leaves on its own thread, holding it until then.
        {
            juce::AudioWorkgroup last = gssTestWorkgroup();
            p.audioWorkgroupContextChanged (last);
            CHECK (settles (helpers, helpers));
        }
        p.releaseResources();
        CHECK (p.helperMembersForTests() == 0 && p.helpersInWorkgroup() == 0 && p.helpersRealtimeForTests() == 0);
        // Known before the helpers start (the processor still has the last one): in it from their start.
        prepare (p, 48000.0);
        CHECK (settles (helpers, helpers));
    }
#else
    std::printf ("  (no audio workgroups on this system: %d helpers follow what the host says, none joins)\n", helpers);
#endif
    p.releaseResources();
    CHECK (p.helperMembersForTests() == 0 && p.helpersInWorkgroup() == 0);
}

void testFeedbackOfNov14()
{
    // The room's light for a layer: A's grains', or, as far as the mix is on B, the sound's.
    CHECK (GssAudioProcessorEditor::roomLightOf (0.7f, 0.0f, 0.9f) == 0.7f && GssAudioProcessorEditor::roomLightOf (0.0f, 1.0f, 0.9f) == 0.9f
           && std::abs (GssAudioProcessorEditor::roomLightOf (0.1f, 0.5f, 0.8f) - 0.4f) < 1.0e-6f && GssAudioProcessorEditor::roomLightOf (0.0f, 1.0f, 0.0f) == 0.0f);

    const double rate = 48000.0;
    const auto raw = [] (GssAudioProcessor& of, const char* id) { return of.getState().getRawParameterValue (id)->load(); };
    // A scene in the simple mode: fanned by the sample's six layers.
    {
        struct Back
        {
            ~Back()
            {
                GssAudioProcessorEditor::firstModeSimple = false;
                gss::settings::file().deleteFile();
            }
        } back;
        gss::settings::file().deleteFile();
        GssAudioProcessorEditor::firstModeSimple = true;
        GssAudioProcessor p;
        prepare (p, rate);
        p.loadSampleForTests (testSample (rate), rate, "partials");
        CHECK (waitForBuilds (p, 1));
        std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
        auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
        CHECK (e != nullptr && e->simpleMode());
        if (e == nullptr)
            return;
        for (int i = 0; i < 12; ++i)
            e->refreshNow();
        juce::String name;
        for (int i = 0; i < 4; ++i)
            name = e->stepPickerForTests (0, 1);
        std::printf ("  feedback: %s in the simple mode: layer 1 at %.0f, layer 6 at %.0f (layers 3 and 4 at %.0f, %.0f)\n", name.toRawUTF8(), static_cast<double> (raw (p, "layer1Pan")),
                     static_cast<double> (raw (p, "layer6Pan")), static_cast<double> (raw (p, "layer3Pan")), static_cast<double> (raw (p, "layer4Pan")));
        CHECK (name == "Tide" && std::abs (raw (p, "layer1Pan") + 60.0f) < 0.6f && std::abs (raw (p, "layer6Pan") - 60.0f) < 0.6f
               && std::abs (raw (p, "layer3Pan") + raw (p, "layer4Pan")) < 0.6f);
    }

    // MAIN's macros.
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    p.setMacroName (2, "Brightness");
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    const auto settle = [&] {
        for (int i = 0; i < 12; ++i)
            e->refreshNow();
    };
    const auto find = [&] (const juce::String& id) -> juce::Component* {
        juce::Component* found = nullptr;
        const std::function<void (juce::Component&)> walk = [&] (juce::Component& c) {
            for (auto* child : c.getChildren())
            {
                if (found == nullptr && child->getComponentID() == id)
                    found = child;
                walk (*child);
            }
        };
        walk (*editor);
        return found;
    };
    const auto shown = [&] (juce::Component* c) {
        if (c == nullptr)
            return false;
        for (; c != nullptr && c != editor.get(); c = c->getParentComponent())
            if (! c->isVisible())
                return false;
        return true;
    };
    const auto place = [&] (juce::Component* c) { return editor->getLocalArea (c, c->getLocalBounds()); };
    settle();
    // (2026-11-25, docs/art/macro_bar.html) The macros in the bar under every page: eight cells across
    // its 60 px under the pages' 680, each its knob, name, value, Link key and count; on every page.
    const auto cellOk = [&] (int k) {
        auto* knob = dynamic_cast<juce::Slider*> (find ("macro" + juce::String (k)));
        if (knob == nullptr || ! shown (knob))
            return false;
        const auto r = place (knob);
        const int left = 104 + 132 * (k - 1);  // (MacroBar::cellLeft, cellWidth)
        return r.getY() >= 680 && r.getBottom() <= 740 && r.getX() >= left && r.getRight() <= left + 132;
    };
    bool row = true;
    for (int k = 1; k <= 8; ++k)
        row = row && cellOk (k) && shown (find ("macroLink" + juce::String (k))) && shown (find ("macroCount" + juce::String (k)));
    CHECK (row && e->spectrumShown() == GssAudioProcessor::slotA && e->trackStrip (0).getHeight() >= 40 && editor->getHeight() * 1200 == editor->getWidth() * 740);
    for (int pg : { 1, 2, 3, 4, 0 })
    {
        e->showPage (pg);
        settle();
        CHECK (cellOk (3));
    }
    auto* third = dynamic_cast<juce::Slider*> (find ("macro3"));
    auto* name = dynamic_cast<juce::Label*> (find ("macroName3"));
    CHECK (name != nullptr && name->getText() == "Brightness");
    third->setValue (40.0, juce::sendNotificationSync);
    CHECK (std::abs (raw (p, "macro3") - 40.0f) < 0.06f);
    settle();
    if (auto* value = dynamic_cast<juce::Label*> (find ("macroValue3")))
        CHECK (value->getText().startsWith ("40"));
    // MAIN: the layers, then each grain opened: the tracks keep their strips (2026-11-26: with
    // HARMONY's header the two no longer fit together, the layers fold again).
    e->toggleFoldForTests (0);
    e->toggleFoldForTests (1);
    settle();
    CHECK (! shown (find ("layer1Offset")) && shown (find ("grainSkew")) && shown (third) && e->trackStrip (0).getHeight() >= 40 && e->trackStrip (1).getHeight() >= 40);
    // A project that had every fold open (all the folds' bits set): as many stay open as leave the tracks their strips.
    GssAudioProcessor q;
    prepare (q, rate);
    q.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (q, 1));
    q.setEditorFolds (0x7f);
    std::unique_ptr<juce::AudioProcessorEditor> other (q.createEditor());
    auto* o = dynamic_cast<GssAudioProcessorEditor*> (other.get());
    for (int i = 0; i < 12; ++i)
        o->refreshNow();
    const auto shownIn = [] (juce::Component& root, const juce::String& id) {
        juce::Component* found = nullptr;
        const std::function<void (juce::Component&)> walk = [&] (juce::Component& c) {
            for (auto* child : c.getChildren())
            {
                if (found == nullptr && child->getComponentID() == id)
                    found = child;
                walk (*child);
            }
        };
        walk (root);
        if (found == nullptr)
            return false;
        for (auto* c = found; c != nullptr && c != &root; c = c->getParentComponent())
            if (! c->isVisible())
                return false;
        return true;
    };
    CHECK (o->trackStrip (0).getHeight() >= 40 && o->trackStrip (1).getHeight() >= 40);
    CHECK ((shownIn (*other, "layer1Offset") || shownIn (*other, "grainSkew")) && shownIn (*other, "macro1") && ! shownIn (*other, "mainMacro1"));
}

// The tracks at the top of the editor (2026-11-13, docs/art/main_compact.html; UI_PLAN decision
// 2): A's and B's strips at y 56, the mix left of them, the gains and the matching right; under
// them the chosen track's spectrum where the page's sections leave it 120 px, else the strips
// alone. A click on a strip: its track's spectrum (the page's open sections folded for it), the
// same strip again: those sections open again; the other strip: that track's spectrum instead.
void testTracksAtTop()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    p.loadSampleForTests (testSample (rate), rate, "second", GssAudioProcessor::slotB);
    CHECK (waitForBuilds (p, 2));
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    const auto settle = [&] {
        for (int i = 0; i < 6; ++i)
            e->refreshNow();  // (not on the screen: the folds and the spectrum at once)
    };
    const auto is = [] (juce::Rectangle<int> r, int x, int y, int w, int h) { return r == juce::Rectangle<int> (x, y, w, h); };
    auto &a = e->trackStrip (0), &b = e->trackStrip (1);
    const auto click = [&] (gssui::TrackStrip& strip) {
        auto source = juce::Desktop::getInstance().getMainMouseSource();
        const juce::Point<float> at { 700.0f, 20.0f };  // (past both clips' ends: beside them)
        const auto mods = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier);
        const juce::MouseEvent down (source, at, mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &strip, &strip, juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1,
                                     false);
        strip.mouseDown (down);
        strip.mouseUp (down.withNewPosition (at));
        settle();
    };
    const auto foldBits = [&] { return p.getEditorFolds() >= 0 ? p.getEditorFolds() : 0x60; };  // (never saved: the layers, each grain, HARMONY and VOICE folded; 2026-11-30)
    const auto layersOpen = [&] { return (foldBits() & 1) != 0; };
    const auto grainOpen = [&] { return (foldBits() & 2) != 0; };
    settle();

    // As a new project has it (everything on MAIN folded, 2026-11-30): the strips of 41, A's spectrum under them.
    std::printf ("  tracks at the top: strips at y %d and %d, %d px high; the spectrum of slot %d at y %d, %d px high\n", a.getY(), b.getY(), a.getHeight(),
                 e->spectrumShown(), e->sampleViewOf (0).getY(), e->sampleViewOf (0).getHeight());
    CHECK (is (a.getBounds(), 86, 56, 834, 41) && is (b.getBounds(), 86, 105, 834, 41) && a.isVisible() && b.isVisible());
    CHECK (e->spectrumShown() == GssAudioProcessor::slotA && e->sampleViewOf (0).isVisible() && ! e->sampleViewOf (1).isVisible()
           && is (e->sampleViewOf (0).getBounds(), 24, 154, 1152, 180));  // (2026-11-30: five folds' lines under the main row)
    CHECK (a.chosen() && ! b.chosen() && a.track().first() >= 0 && b.track().first() >= 0);

    // B's strip clicked: B's spectrum in the same place, nothing folded (there was room already).
    click (b);
    CHECK (e->spectrumShown() == GssAudioProcessor::slotB && e->sampleViewOf (1).isVisible() && ! e->sampleViewOf (0).isVisible()
           && is (e->sampleViewOf (1).getBounds(), 24, 154, 1152, 180) && b.chosen() && ! a.chosen() && ! layersOpen() && ! grainOpen());
    // ... and again: nothing to open again, it stays.
    click (b);
    CHECK (e->spectrumShown() == GssAudioProcessor::slotB && ! layersOpen() && ! grainOpen());

    // The layers opened by hand: HARMONY folds to leave the strips their room (2026-11-26), no room for a
    // spectrum, the strips alone (66 each, sharing it).
    p.setEditorFolds (foldBits() | 1);
    editor.reset();
    editor.reset (p.createEditor());
    e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    if (e == nullptr)
        return;
    settle();
    auto &a2 = e->trackStrip (0), &b2 = e->trackStrip (1);
    CHECK (e->spectrumShown() < 0 && ! e->sampleViewOf (0).isVisible() && ! e->sampleViewOf (1).isVisible());
    CHECK (is (a2.getBounds(), 86, 56, 834, 46) && is (b2.getBounds(), 86, 110, 834, 46) && ! a2.chosen() && ! b2.chosen());  // (2026-11-30: 46 each)
    // (a spectrum not shown is still laid at a size it could have: what asks for its plot gets one)
    CHECK (e->sampleViewOf (0).getHeight() >= 120 && e->sampleViewOf (1).getHeight() >= 120);
    // A's strip clicked: the open section folds (the layers), A's spectrum comes in.
    click (a2);
    CHECK (e->spectrumShown() == GssAudioProcessor::slotA && ! layersOpen() && ! grainOpen() && a2.chosen()
           && is (e->sampleViewOf (0).getBounds(), 24, 154, 1152, 180));
    // B's: its spectrum instead, the sections as they are.
    click (b2);
    CHECK (e->spectrumShown() == GssAudioProcessor::slotB && ! layersOpen() && ! grainOpen());
    // B's again: those sections open again, the strips alone.
    click (b2);
    CHECK (e->spectrumShown() < 0 && layersOpen() && ! grainOpen() && is (a2.getBounds(), 86, 56, 834, 46));

    // SPACE: the room in their place; back on MAIN they are there again.
    e->showPage (3);
    settle();
    CHECK (! a2.isVisible() && ! b2.isVisible() && ! e->windowsShown() && e->spectrumShown() < 0);
    e->showPage (0);
    settle();
    CHECK (a2.isVisible() && b2.isVisible() && e->windowsShown());

    // An empty B: its strip says what to do with it.
    p.clearSample (GssAudioProcessor::slotB);
    waitForBuilds (p, p.getStatus().builds + 1);
    settle();
    CHECK (b2.track().first() < 0 && a2.track().first() >= 0);
}

// SPACE and FX side by side (2026-11-14, docs/art/spacefx_side.html; UI_PLAN decision 3): the
// room on the left, the controls on the right, both there at once. The room, now nearly square,
// has its own camera: the floor's near edge near the bottom and inside the room's width, its far
// edge half way up and half as wide; a wide room (as it was) is drawn as before.
void testSpaceSideBySide()
{
    using namespace gsslayout;
    const auto sides = spaceSides();
    CHECK (sides.room == juce::Rectangle<float> (24.0f, 56.0f, 560.0f, 606.0f) && sides.controls == juce::Rectangle<float> (600.0f, 56.0f, 576.0f, 606.0f));
    CHECK (sides.room.getBottom() == height - bottomMargin && sides.controls.getRight() == right);

    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    for (const int page : { 3, 4 })
    {
        e->showPage (page);
        for (int i = 0; i < 8; ++i)
            e->refreshNow();
        const auto room = e->spaceView().getBounds(), controls = e->spaceControlsForTests (page == 4).getBounds();
        std::printf ("  side by side, page %d: the room %s, the controls %s\n", page, room.toString().toRawUTF8(), controls.toString().toRawUTF8());
        CHECK (e->spaceView().isVisible() && room == sides.room.toNearestInt() && controls == sides.controls.toNearestInt());
    }

    // The camera of a room that shape, alone.
    gssui::SpaceView square;
    square.setBounds (0, 0, 560, 606);
    const auto nearL = square.floorAt (-1.0f, 0.0f), nearR = square.floorAt (1.0f, 0.0f), farL = square.floorAt (-1.0f, 1.0f), farR = square.floorAt (1.0f, 1.0f);
    std::printf ("  the square room's floor: near %.0f..%.0f at y %.0f, far %.0f..%.0f at y %.0f\n", nearL.x, nearR.x, nearL.y, farL.x, farR.x, farL.y);
    CHECK (nearL.x >= 8.0f && nearR.x <= 552.0f && nearR.x - nearL.x > 480.0f);            // (inside the room, most of its width)
    CHECK (std::abs (nearL.y - 0.88f * 606.0f) < 2.0f && std::abs (farL.y - 0.50f * 606.0f) < 2.0f);
    CHECK (std::abs ((farR.x - farL.x) - 0.5f * (nearR.x - nearL.x)) < 2.0f);              // (half as wide at the back)
    for (const auto at : { juce::Point<float> (-0.6f, 0.2f), juce::Point<float> (0.3f, 0.75f), juce::Point<float> (1.0f, 1.0f) })
    {
        float x = 9.0f, z = 9.0f;
        CHECK (square.floorOf (square.floorAt (at.x, at.y), x, z) && std::abs (x - at.x) < 1.0e-3f && std::abs (z - at.y) < 1.0e-3f);
    }
    // A light's lamp (where its cone starts): above its place on the floor, near the room's top.
    CHECK (square.lampAt (0.0f, 0.5f).y < 60.0f && square.lampAt (0.0f, 0.5f).y < square.floorAt (0.0f, 0.5f).y - 250.0f);

    // A wide room: the camera it had.
    gssui::SpaceView wide;
    wide.setBounds (0, 0, 1152, 400);
    const auto wNear = wide.floorAt (1.0f, 0.0f), wFar = wide.floorAt (1.0f, 1.0f);
    const float f = (0.89f * 400.0f - 100.0f) * 2.3f / 1.1f;
    CHECK (std::abs (wNear.y - 356.0f) < 0.01f && std::abs (wNear.x - (576.0f + f * 1.95f / 2.3f)) < 0.01f);
    CHECK (std::abs (wFar.y - (100.0f + f * 1.1f / 6.9f)) < 0.01f && std::abs (wFar.x - (576.0f + f * 1.95f / 6.9f)) < 0.01f);
    CHECK (std::abs (wide.lampAt (0.0f, 0.0f).y - (100.0f + f * (1.1f - 2.65f) / 2.3f)) < 0.01f);
}

// The column's sub-sections (2026-11-14, docs/art/spacefx_side.html; UI_PLAN decision 4): each view
// of SPACE's and FX's controls is a few sub-sections under headings. A click on a heading folds
// or opens it; opening one that leaves the others no room folds the one opened longest ago; a
// folded one's controls are not shown. Each view keeps its own. What is open always fits the
// column, with 6 layers or with 16. The glass: the pane whose sub-section is opened is the pane
// in focus (the room's too), and a pane picked in the room opens its sub-section.
void testSpaceSections()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    using Kind = gssui::SpaceSelection::Kind;
    const auto settle = [&] {
        for (int i = 0; i < 6; ++i)
            e->refreshNow();
    };
    const auto click = [&] (gssui::SpaceControls& controls, const char* name) {
        auto* c = controls.controlForTests (name);
        CHECK (c != nullptr);
        if (c == nullptr)
            return;
        const auto at = c->getLocalBounds().getCentre().toFloat();
        c->mouseUp (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys(), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, c, c,
                                      juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1, false));
        settle();
    };
    const auto open = [] (gssui::SpaceControls& controls) { return controls.openSections().joinIntoString (" "); };
    const float room = static_cast<float> (gssui::SpaceControls::height) - 110.0f;  // (under the rail and the title row)

    // SPACE, a layer: its three, all open (they fit exactly); folded and opened by their headings.
    e->showPage (3);
    auto& space = e->spaceControlsForTests (false);
    space.select (Kind::layer, 1);
    settle();
    CHECK (open (space) == "place motion options" && space.sectionsHeight() <= room);
    CHECK (space.controlNames().contains ("Pan") && space.controlNames().contains ("ORBIT") && space.controlNames().contains ("Flow"));
    click (space, "Fold Motion");
    CHECK (open (space) == "place options" && ! space.controlNames().contains ("ORBIT") && space.controlNames().contains ("Pan"));
    click (space, "Fold Motion");
    CHECK (open (space) == "place options motion" && space.controlNames().contains ("ORBIT"));
    // ... each view its own: ALL LAYERS has its two, the layer's three as they were left.
    space.select (Kind::all);
    settle();
    CHECK (open (space) == "room motion" && space.sectionsHeight() <= room);
    space.select (Kind::layer, 3);
    settle();
    CHECK (open (space) == "place options motion");

    // FX, a layer: the material and the glitches at first; the particles opened, the one opened
    // longest ago (the material) folds, its controls gone.
    e->showPage (4);
    auto& fx = e->spaceControlsForTests (true);
    fx.select (Kind::layer, 1);
    settle();
    CHECK (open (fx) == "material glitches" && fx.sectionsHeight() <= room);
    CHECK (fx.controlNames().contains ("Stretch") && ! fx.controlNames().contains ("Disperse time") && fx.controlNames().contains ("Ratchet chance"));
    click (fx, "Fold Particles");
    CHECK (open (fx) == "glitches particles" && fx.sectionsHeight() <= room);
    CHECK (! fx.controlNames().contains ("Stretch") && fx.controlNames().contains ("Disperse time") && fx.controlNames().contains ("Ratchet chance"));
    click (fx, "Fold Material");
    CHECK (open (fx) == "material" && fx.sectionsHeight() <= room);  // (the two with cards do not fit together: the particles fold too)

    // The glass: one pane's at a time; a heading opened is the pane in focus, a pane picked in
    // the room opens its own.
    fx.select (Kind::glass);
    settle();
    CHECK (open (fx) == "pane1" && fx.selection().pane == 0);
    click (fx, "Fold Glass 2");
    CHECK (open (fx) == "pane2" && fx.selection().pane == 1 && fx.sectionsHeight() <= room);
    fx.selectFromRoom (gssui::SpaceView::paneObject + 2);
    settle();
    CHECK (open (fx) == "pane3" && fx.selection().pane == 2);
    fx.select (Kind::all);
    settle();
    fx.selectFromRoom (gssui::SpaceView::paneObject);
    settle();
    CHECK (fx.selection().kind == Kind::glass && open (fx) == "pane1" && fx.selection().pane == 0);

    // Every view, with 6 layers and with 16: what is open fits the column, and something is open.
    for (const int layers : { 6, 16 })
    {
        if (layers == 16)
        {
            const int before = p.getStatus().builds;
            setParameter (p, "layers", 16.0f);
            waitForBuilds (p, before + 1);
            for (int i = 0; i < 300 && p.getStatus().busy; ++i)
                waitForBuilds (p, p.getStatus().builds + 1);
            settle();
            settle();
        }
        for (const bool onFx : { false, true })
        {
            e->showPage (onFx ? 4 : 3);
            auto& controls = e->spaceControlsForTests (onFx);
            for (const Kind kind : onFx ? std::vector<Kind> { Kind::all, Kind::layer, Kind::well, Kind::fog, Kind::strings, Kind::glass }
                                        : std::vector<Kind> { Kind::all, Kind::layer, Kind::attacks })
            {
                controls.select (kind, kind == Kind::layer ? layers - 1 : 0);
                settle();
                const bool fits = controls.sectionsHeight() <= room && controls.openSections().size() >= 1;
                if (! fits)
                    std::printf ("  sections: %d layers, %s, view %d: %.0f px open (%s)\n", layers, onFx ? "FX" : "SPACE", static_cast<int> (kind),
                                 static_cast<double> (controls.sectionsHeight()), open (controls).toRawUTF8());
                CHECK (fits);
            }
        }
    }
    auto& spaceNow = e->spaceControlsForTests (false);
    e->showPage (3);
    spaceNow.select (Kind::all);
    settle();
    std::printf ("  sections: with 16 layers SPACE's ALL LAYERS has open: %s (%.0f of %.0f px)\n", open (spaceNow).toRawUTF8(), static_cast<double> (spaceNow.sectionsHeight()),
                 static_cast<double> (room));
    CHECK (spaceNow.openSections().contains ("motion") && spaceNow.controlNames().contains ("Layer 16 motion"));
}

// The SPACE page (2026-11-07, stage 5f): the room in place of the windows; a light's spot dragged
// moves its layer (pan, distance), its ring spreads it, a double click centres it; the attacks'
// own place shown once switched on; back on MAIN the windows again.
void testSpacePage()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    if (e == nullptr)
        return;
    e->showPage (3);
    for (int i = 0; i < 40; ++i)
        e->refreshNow();  // (the page's crossfade: not on the screen, at once)
    auto& room = e->spaceView();
    const bool roomShown = room.isVisible() && ! e->windowsShown();
    setParameter (p, "layer2Pan", -50.0f);
    setParameter (p, "layer2Distance", 30.0f);
    setParameter (p, "layer2Spread", 20.0f);
    e->refreshNow();
    auto source = juce::Desktop::getInstance().getMainMouseSource();
    const auto left = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier);
    const auto event = [&] (juce::Point<float> at, juce::Point<float> down, juce::ModifierKeys mods, int clicks = 1) {
        return juce::MouseEvent (source, at, mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &room, &room, juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(),
                                 clicks, at != down);
    };
    bool ring = true;
    const auto spot = room.spotOf (1);
    const int found = room.cloudAt (spot, ring);
    // Its spot dragged to the right: further right.
    room.mouseDown (event (spot, spot, left));
    room.mouseDrag (event (spot.translated (80.0f, 0.0f), spot, left));
    room.mouseUp (event (spot.translated (80.0f, 0.0f), spot, left.withoutMouseButtons()));
    const float pan = p.getState().getRawParameterValue ("layer2Pan")->load();
    const float distance = p.getState().getRawParameterValue ("layer2Distance")->load();
    e->refreshNow();
    // Its ring's front pulled further out: wider.
    bool onRing = false;
    const auto front = room.ringOf (1);
    const int ringFound = room.cloudAt (front, onRing);
    room.mouseDown (event (front, front, left));
    room.mouseDrag (event (front.translated (0.0f, 30.0f), front, left));
    room.mouseUp (event (front.translated (0.0f, 30.0f), front, left.withoutMouseButtons()));
    const float spread = p.getState().getRawParameterValue ("layer2Spread")->load();
    e->refreshNow();
    // A double click on its spot: back to the centre.
    const auto at = room.spotOf (1);
    room.mouseDoubleClick (event (at, at, left, 2));
    const float panAfter = p.getState().getRawParameterValue ("layer2Pan")->load(), spreadAfter = p.getState().getRawParameterValue ("layer2Spread")->load();
    // The scenes (2026-11-07): Vortex sets every layer's orbit and the stagger, the whole sound's
    // too; Still puts them all back.
    const auto raw = [&p] (const char* id) { return p.getState().getRawParameterValue (id)->load(); };
    const juce::String vortexSaid = e->chooseSceneForTests (2);
    const bool vortex = juce::roundToInt (raw ("layer1Motion")) == static_cast<int> (gss::Motion::orbit)
                        && juce::roundToInt (raw ("layer8Motion")) == static_cast<int> (gss::Motion::orbit)
                        && juce::roundToInt (raw ("wholeMotion")) == static_cast<int> (gss::Motion::orbit) && std::abs (raw ("layer3MotionAmount") - 80.0f) < 0.2f
                        && std::abs (raw ("motionStagger") - 30.0f) < 0.2f && std::abs (raw ("layer1Spread") - 20.0f) < 0.2f;
    const bool vortexFree = juce::roundToInt (raw ("layer1Clock")) == static_cast<int> (gss::MotionClock::free)
                            && juce::roundToInt (raw ("wholeClock")) == static_cast<int> (gss::MotionClock::free);
    e->chooseSceneForTests (5);
    const bool prismAuto = juce::roundToInt (raw ("layer1Clock")) == static_cast<int> (gss::MotionClock::automatic);
    e->chooseSceneForTests (6);
    const bool wind = juce::roundToInt (raw ("layer2Flow")) == static_cast<int> (gss::Flow::fall) && raw ("layer1Pan") < -50.0f && vortexFree && prismAuto;
    const juce::String stillSaid = e->chooseSceneForTests (0);
    bool still = raw ("motionStagger") == 0.0f && raw ("wholeMotion") == 0.0f && raw ("wholeSpread") == 0.0f;
    for (int k = 1; k <= 8; ++k)
    {
        const juce::String id = "layer" + juce::String (k);
        still = still && raw ((id + "Motion").toRawUTF8()) == 0.0f && raw ((id + "Flow").toRawUTF8()) == 0.0f && raw ((id + "Pan").toRawUTF8()) == 0.0f
                && raw ((id + "Distance").toRawUTF8()) == 0.0f && raw ((id + "Spread").toRawUTF8()) == 0.0f;
    }
    std::printf ("  SPACE scenes: Vortex %s (the menu: %s), Wind %s, Still %s (the menu: %s)\n", vortex ? "set" : "NOT set", vortexSaid.toRawUTF8(),
                 wind ? "set" : "NOT set", still ? "everything back" : "NOT back", stillSaid.toRawUTF8());
    CHECK (vortex && wind && still && vortexSaid == "Scene: Vortex" && stillSaid == "Scene: Still");
    e->showPage (0);
    for (int i = 0; i < 40; ++i)
        e->refreshNow();
    std::printf ("  SPACE page: the room shown %s; layer 2 found at its spot %d (ring %s); dragged: pan %.1f %%, distance %.1f %%; its ring %d (%s): "
                 "spread %.1f %%; double click: pan %.1f %%, spread %.1f %%; back on MAIN the windows %s\n",
                 roomShown ? "yes" : "NO", found, ring ? "yes" : "no", pan, distance, ringFound, onRing ? "ring" : "spot", spread, panAfter, spreadAfter,
                 e->windowsShown() ? "shown" : "NOT shown");
    CHECK (roomShown && found == 1 && ! ring && pan > -45.0f && std::abs (distance - 30.0f) < 3.0f);
    CHECK (ringFound == 1 && onRing && spread > 25.0f && panAfter == 0.0f && spreadAfter == 0.0f && e->windowsShown());
}

// SPACE and FX redone (2026-11-09, docs/art/space_ui.html): each page opens on ALL LAYERS; a layer
// chosen (on the strip or by its light in the room) shows its own controls, its light in full, the
// others dimmer; Alt-click solos; the master over every layer's own (what is dragged in the room is
// what is heard, its own place set from it; at its defaults the sound to the bit; centred layers
// under any width the sound to the bit); the effects' and objects' switches (on: the amount where
// the switch alone is heard); the presets (every layer or the one chosen; the room's objects; lit
// until changed); copied to all layers; Classic: the whole sound's one cloud.
void testSpaceControls()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    const auto raw = [&p] (const char* id) { return p.getState().getRawParameterValue (id)->load(); };
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    if (e == nullptr)
        return;
    using Kind = gssui::SpaceSelection::Kind;
    e->showPage (3);
    for (int i = 0; i < 40; ++i)
        e->refreshNow();
    auto& space = e->spaceControlsForTests (false);
    auto& fx = e->spaceControlsForTests (true);
    auto& room = e->spaceView();
    const bool opensOnAll = space.selection().kind == Kind::all && space.headerSaid().startsWith ("ALL LAYERS") && room.selectedThing() == -1
                            && ! space.chipArea (Kind::layer, 1).isEmpty() && ! space.chipArea (Kind::attacks).isEmpty();
    // (2026-11-09 review) A layer's motion window clicked on ALL LAYERS: chosen, the panel made again
    // on the next tick (not under the window's own click); a knob held while the panel is made again:
    // its gesture ended.
    struct Gestures final : juce::AudioProcessorParameter::Listener
    {
        int begun = 0, ended = 0;
        void parameterValueChanged (int, float) override {}
        void parameterGestureChanged (int, bool starting) override { ++(starting ? begun : ended); }
    } gestures;
    auto* widthParam = p.getState().getParameter ("spaceWidth");
    widthParam->addListener (&gestures);
    auto source0 = juce::Desktop::getInstance().getMainMouseSource();
    const auto click = [&] (juce::Component* c) {
        if (c == nullptr)
            return;
        const auto at = c->getLocalBounds().getCentre().toFloat();
        c->mouseUp (juce::MouseEvent (source0, at, juce::ModifierKeys(), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, c, c, juce::Time::getCurrentTime(), at,
                                      juce::Time::getCurrentTime(), 1, false));
    };
    click (space.controlForTests ("Layer 2 motion"));
    e->refreshNow();
    const bool windowChose = space.selection().kind == Kind::layer && space.selection().layer == 1 && space.headerSaid().startsWith ("LAYER 2");
    space.select (Kind::all);
    e->refreshNow();
    if (auto* knob = space.controlForTests ("Width"))
    {
        const auto at = dynamic_cast<gssui::KnobWidget*> (knob)->centre() - knob->getPosition().toFloat();
        knob->mouseDown (juce::MouseEvent (source0, at, juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, knob, knob,
                                           juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1, false));
    }
    space.select (Kind::attacks);
    e->refreshNow();
    const bool gestureEnded = gestures.begun == 1 && gestures.ended == 1;
    widthParam->removeListener (&gestures);
    // A layer chosen on the strip: its own controls; its light in full in the room.
    space.select (Kind::layer, 1);
    e->refreshNow();
    const bool layerShown = space.headerSaid().startsWith ("LAYER 2") && room.selectedThing() == 1 && space.controlForTests ("ORBIT") != nullptr
                            && space.controlForTests ("Width") == nullptr;
    // Its light clicked in the room (layer 3's spot): chosen; Alt-clicked (layer 4's): soloed, the choice kept.
    setParameter (p, "layer3Pan", -60.0f);
    setParameter (p, "layer4Pan", 60.0f);
    e->refreshNow();
    auto source = juce::Desktop::getInstance().getMainMouseSource();
    const auto left = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier);
    const auto event = [&] (juce::Component* c, juce::Point<float> at, juce::Point<float> down, juce::ModifierKeys mods, int clicks = 1) {
        return juce::MouseEvent (source, at, mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, c, c, juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), clicks,
                                 at != down);
    };
    const auto spot3 = room.spotOf (2);
    room.mouseDown (event (&room, spot3, spot3, left));
    room.mouseUp (event (&room, spot3, spot3, left.withoutMouseButtons()));
    e->refreshNow();
    const bool roomChose = space.selection().kind == Kind::layer && space.selection().layer == 2 && room.selectedThing() == 2;
    const auto spot4 = room.spotOf (3);
    room.mouseDown (event (&room, spot4, spot4, left.withFlags (juce::ModifierKeys::altModifier)));
    room.mouseUp (event (&room, spot4, spot4, juce::ModifierKeys (juce::ModifierKeys::altModifier)));
    e->refreshNow();
    const bool altSolo = raw ("layer4Solo") > 0.5f && space.selection().layer == 2;
    setParameter (p, "layer4Solo", 0.0f);
    // The master: Width 50 %: the room shows layer 3 at half its pan; dragged right, its own pan from it.
    space.select (Kind::all);
    setParameter (p, "spaceWidth", 50.0f);
    e->refreshNow();
    const float shownX = room.spotOf (2).x, ownX = room.spotOf (2).x;
    juce::ignoreUnused (ownX);
    float x3 = 0.0f, z3 = 0.0f;
    const bool lit3 = room.lightPlace (2, x3, z3);
    juce::ignoreUnused (lit3);
    const auto from = room.spotOf (2);
    room.mouseDown (event (&room, from, from, left));
    room.mouseDrag (event (&room, from.translated (60.0f, 0.0f), from, left));
    room.mouseUp (event (&room, from.translated (60.0f, 0.0f), from, left.withoutMouseButtons()));
    e->refreshNow();
    const float panAfter = raw ("layer3Pan");
    const auto heard = GssAudioProcessor::underMaster ({ panAfter / 100.0f, 0.0f, 0.0f }, 50.0f, 0.0f, 100.0f);
    const bool masterShown = std::abs (shownX - room.spotOf (2).x) > 10.0f && panAfter > -60.0f && heard.x > -0.3f;
    setParameter (p, "spaceWidth", 100.0f);
    // A clamped master not undone: Width 150 %, layer 3 at 80 % (shown at the right wall); its ring
    // pulled out: its spread, its pan kept.
    setParameter (p, "layer3Pan", 80.0f);
    setParameter (p, "layer3Spread", 10.0f);
    setParameter (p, "spaceWidth", 150.0f);
    e->refreshNow();
    const auto ringFront = room.ringOf (2);
    room.mouseDown (event (&room, ringFront, ringFront, left));
    room.mouseDrag (event (&room, ringFront.translated (0.0f, 30.0f), ringFront, left));
    room.mouseUp (event (&room, ringFront.translated (0.0f, 30.0f), ringFront, left.withoutMouseButtons()));
    e->refreshNow();
    const bool panKept = raw ("layer3Pan") == 80.0f && raw ("layer3Spread") > 12.0f;
    setParameter (p, "spaceWidth", 100.0f);
    // The motion's master: each layer's amount scaled (the room draws what is heard).
    setParameter (p, "layer1Motion", static_cast<float> (gss::Motion::swing));
    setParameter (p, "layer1MotionAmount", 60.0f);
    setParameter (p, "motionMaster", 50.0f);
    const bool motionScaled = std::abs (p.getShownMotion (0).amount - 0.3f) < 1.0e-4f;
    setParameter (p, "motionMaster", 100.0f);
    // FX: the objects' page; a light only chooses its layer there. (Its light dragged on SPACE chose
    // layer 3: back to ALL first; one choice for both pages.)
    const bool dragChose = space.selection().kind == Kind::layer && space.selection().layer == 2;
    space.select (Kind::all);
    e->showPage (4);
    for (int i = 0; i < 40; ++i)
        e->refreshNow();
    const bool fxPage = room.fxPage() && fx.selection().kind == Kind::all && fx.headerSaid().startsWith ("ALL LAYERS")
                        && fx.controlForTests ("Bead 0 1") != nullptr && ! fx.chipArea (Kind::well).isEmpty();
    if (! fxPage)
        std::printf ("  (FX: room %d, kind %d, header '%s', bead %d, well chip %d)\n", room.fxPage() ? 1 : 0, static_cast<int> (fx.selection().kind),
                     fx.headerSaid().toRawUTF8(), fx.controlForTests ("Bead 0 1") != nullptr ? 1 : 0, fx.chipArea (Kind::well).isEmpty() ? 0 : 1);
    const float panBefore = raw ("layer3Pan");
    const auto at3 = room.spotOf (2);
    room.mouseDown (event (&room, at3, at3, left));
    room.mouseDrag (event (&room, at3.translated (50.0f, 0.0f), at3, left));
    room.mouseUp (event (&room, at3.translated (50.0f, 0.0f), at3, left.withoutMouseButtons()));
    e->refreshNow();
    const bool fxChoose = fx.selection().kind == Kind::layer && fx.selection().layer == 2 && raw ("layer3Pan") == panBefore;
    // A bead: layer 1's stretch on (its amount from an old project's 0 to the default); off again.
    setParameter (p, "layer1Stretch", 0.0f);
    fx.select (Kind::all);
    e->refreshNow();
    auto* bead = fx.controlForTests ("Bead 0 1");
    if (bead != nullptr)
    {
        const auto c = bead->getLocalBounds().getCentre().toFloat();
        bead->mouseUp (event (bead, c, c, juce::ModifierKeys()));
    }
    const bool beadOn = raw ("layer1StretchOn") > 0.5f && std::abs (raw ("layer1Stretch") - 40.0f) < 0.01f;
    if (bead != nullptr)
    {
        const auto c = bead->getLocalBounds().getCentre().toFloat();
        bead->mouseUp (event (bead, c, c, juce::ModifierKeys()));
    }
    const bool beadOff = raw ("layer1StretchOn") < 0.5f && std::abs (raw ("layer1Stretch") - 40.0f) < 0.01f;
    // The sound presets: Bell into every layer; Harp into layer 2 only; lit until changed.
    fx.applySound (1);
    bool bell = true;
    for (int k = 1; k <= 8; ++k)
    {
        const juce::String id = "layer" + juce::String (k);
        bell = bell && raw ((id + "StretchOn").toRawUTF8()) > 0.5f && std::abs (raw ((id + "Stretch").toRawUTF8()) - 45.0f) < 0.01f
               && raw ((id + "ExciteOn").toRawUTF8()) > 0.5f && raw ((id + "DisperseOn").toRawUTF8()) < 0.5f;
    }
    e->refreshNow();
    const bool bellLit = fx.selection().sound == 1;
    fx.select (Kind::layer, 1);
    const_cast<gssui::SpaceSelection&> (fx.selection()).scopeAll = false;
    fx.applySound (5);
    const bool harp = raw ("layer2DisperseOn") > 0.5f && raw ("layer2StretchOn") < 0.5f && raw ("layer1StretchOn") > 0.5f && raw ("layer1DisperseOn") < 0.5f
                      && std::abs (raw ("layer2Disperse") - 180.0f) < 0.01f;
    setParameter (p, "layer2Disperse", 150.0f);
    e->refreshNow();
    const bool unlit = fx.selection().sound == -1;
    const_cast<gssui::SpaceSelection&> (fx.selection()).scopeAll = true;
    // Copied to all layers: layer 2's effects (its dispersion) into every other.
    if (auto* copy = fx.controlForTests ("Copy to all layers"))
    {
        const auto c = copy->getLocalBounds().getCentre().toFloat();
        copy->mouseUp (event (copy, c, c, juce::ModifierKeys()));
    }
    const bool copied = raw ("layer7DisperseOn") > 0.5f && std::abs (raw ("layer7Disperse") - 150.0f) < 0.01f && raw ("layer7StretchOn") < 0.5f;
    // The room presets: Black hole (the well and the fog), Empty (nothing).
    fx.applyRoom (5);
    const bool blackHole = raw ("wellOn") > 0.5f && raw ("fogOn") > 0.5f && raw ("stringsOn") < 0.5f && raw ("glass1On") < 0.5f
                           && std::abs (raw ("wellAmount") - 90.0f) < 0.01f;
    fx.applyRoom (0);
    const bool empty = raw ("wellOn") < 0.5f && raw ("fogOn") < 0.5f;
    // An object chosen: its own controls, it brighter in the room.
    fx.select (Kind::well);
    e->refreshNow();
    const bool well = fx.headerSaid().contains ("GRAVITY WELL") && room.selectedThing() == gssui::SpaceView::wellObject
                      && fx.hotObject() == gssui::SpaceView::wellObject && fx.controlForTests ("Pull") != nullptr;
    // Back on SPACE: the well is not SPACE's (back to ALL there).
    e->showPage (3);
    for (int i = 0; i < 40; ++i)
        e->refreshNow();
    const bool spaceHome = space.selection().kind == Kind::all && ! room.fxPage();
    // Classic: the whole sound's one cloud.
    setParameter (p, "layerMode", 1.0f);
    for (int i = 0; i < 300 && p.getStatus().busy; ++i)
        waitForBuilds (p, p.getStatus().builds + 1);
    for (int i = 0; i < 40; ++i)
        e->refreshNow();
    const bool classic = space.selection().kind == Kind::whole && space.headerSaid().startsWith ("WHOLE SOUND") && space.chipArea (Kind::all).isEmpty()
                         && ! space.chipArea (Kind::whole).isEmpty();
    setParameter (p, "layerMode", 0.0f);
    std::printf ("  SPACE / FX controls: opens on ALL %s; a layer %s; chosen in the room %s; Alt-click solo %s; Width 50 %% shown and dragged %s (pan %.1f %%); "
                 "motion master %s; FX %s, a light only chooses %s; a bead on %s / off %s; Bell %s (lit %s), Harp into one %s, unlit when changed %s; copied %s; "
                 "Black hole %s, Empty %s; the well %s; SPACE home %s; Classic %s\n",
                 opensOnAll ? "yes" : "NO", layerShown ? "shown" : "NOT", roomChose ? "yes" : "NO", altSolo ? "yes" : "NO", masterShown ? "yes" : "NO", panAfter,
                 motionScaled ? "yes" : "NO", fxPage ? "shown" : "NOT", fxChoose ? "yes" : "NO", beadOn ? "yes" : "NO", beadOff ? "yes" : "NO", bell ? "set" : "NOT",
                 bellLit ? "yes" : "NO", harp ? "yes" : "NO", unlit ? "yes" : "NO", copied ? "yes" : "NO", blackHole ? "set" : "NOT", empty ? "set" : "NOT",
                 well ? "shown" : "NOT", spaceHome ? "yes" : "NO", classic ? "yes" : "NO");
    CHECK (opensOnAll && layerShown && roomChose && altSolo && masterShown && motionScaled && dragChose);
    std::printf ("  (review: a motion window chose its layer %s; a knob held through the panel made again: gestures %d begun, %d ended; a clamped pan kept "
                 "through a spread drag %s)\n",
                 windowChose ? "yes" : "NO", gestures.begun, gestures.ended, panKept ? "yes" : "NO");
    CHECK (windowChose && gestureEnded && panKept);
    CHECK (fxPage && fxChoose && beadOn && beadOff && bell && bellLit && harp && unlit && copied);
    CHECK (blackHole && empty && well && spaceHome && classic);
}

// The presets behind a key at the title's right, sixteen layers, switches in one stroke (2026-11-10,
// the user's): SPACE's ALL LAYERS has a "Presets" key beside its title: clicked, the page's body
// gives way to the factory scenes, a window each (its picture moving); a window clicked sets the
// scene and the browser stays; the key again (or a chip chosen) closes it. FX the same with the
// sound presets and the room presets. Sixteen layers: every layer has its own mute, place, motion
// and effects (parameters, a bead in every row, a chip, a motion window). A press on a bead dragged
// across its row switches every bead it passes to what the first one became; the strip's M and S
// the same. A motion's window no longer chosen goes dark by itself (Classic's page: it stayed lit
// until the mouse passed over it).
void testSpacePresetsAndLayers()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    const auto raw = [&p] (const juce::String& id) {
        const auto* v = p.getState().getRawParameterValue (id);
        return v != nullptr ? v->load() : -1.0f;
    };
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (e != nullptr);
    if (e == nullptr)
        return;
    using Kind = gssui::SpaceSelection::Kind;
    using Browse = gssui::SpaceSelection::Browse;
    // (the pages' states tick 15 times a second by the clock: a settle spans some)
    const auto settle = [&] (int ticks = 4) {
        for (int i = 0; i < ticks; ++i)
        {
            juce::Thread::sleep (40);
            e->refreshNow();
        }
    };
    auto source = juce::Desktop::getInstance().getMainMouseSource();
    const auto left = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier);
    const auto event = [&] (juce::Component* c, juce::Point<float> at, juce::Point<float> down, juce::ModifierKeys mods) {
        return juce::MouseEvent (source, at, mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, c, c, juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1, at != down);
    };
    const auto click = [&] (juce::Component* c) {
        if (c == nullptr)
            return;
        const auto at = c->getLocalBounds().getCentre().toFloat();
        c->mouseUp (event (c, at, at, juce::ModifierKeys()));
    };
    e->showPage (3);
    settle (8);
    auto& space = e->spaceControlsForTests (false);
    auto& fx = e->spaceControlsForTests (true);
    const int layers = p.getOverview() != nullptr ? p.getOverview()->layers : 6;

    // SPACE: the key beside the title; the scenes behind it.
    const bool keyThere = space.headerSaid().startsWith ("ALL LAYERS") && space.controlForTests ("Presets") != nullptr
                          && space.controlForTests ("Scene Vortex") == nullptr && space.controlForTests ("Width") != nullptr;
    // (2026-11-14: the controls a column beside the room; its title row 72 px down it, 24 high)
    const auto column = space.getBounds();
    const bool keyBesideTitle = space.controlAt ("Presets").x > column.getX() + 100 && space.controlAt ("Presets").x < column.getX() + 330
                                && std::abs (space.controlAt ("Presets").y - (column.getY() + 84)) <= 3;
    click (space.controlForTests ("Presets"));
    settle();
    int cards = 0;
    for (int i = 0; i < gss::numSpaceScenes; ++i)
        cards += space.controlForTests (juce::String ("Scene ") + gss::spaceScene (i, layers).name) != nullptr ? 1 : 0;
    const bool opened = space.selection().browse == Browse::scenes && cards == gss::numSpaceScenes && space.controlForTests ("Width") == nullptr
                        && space.headerSaid().startsWith ("ALL LAYERS") && space.controlForTests ("Presets") != nullptr;
    click (space.controlForTests ("Scene Vortex"));
    settle();
    const auto vortex = gss::spaceScene (2, layers);
    const bool applied = juce::roundToInt (raw ("layer1Motion")) == static_cast<int> (vortex.motions[0].kind) && space.selection().scene == 2
                         && space.selection().browse == Browse::scenes && space.controlForTests ("Scene Vortex") != nullptr;
    click (space.controlForTests ("Presets"));
    settle();
    const bool closed = space.selection().browse == Browse::none && space.controlForTests ("Width") != nullptr && space.controlForTests ("Scene Vortex") == nullptr;
    // (a chip chosen while it is open: closed, the layer's page; no key there: a scene is every layer's)
    click (space.controlForTests ("Presets"));
    settle();
    space.select (Kind::layer, 1);
    settle();
    const bool chipCloses = space.selection().browse == Browse::none && space.headerSaid().startsWith ("LAYER 2") && space.controlForTests ("Presets") == nullptr
                            && space.controlForTests ("ORBIT") != nullptr && space.controlForTests ("Stagger") != nullptr;
    space.select (Kind::all);
    settle();
    std::printf ("  presets behind a key: SPACE's key %s (beside the title %s, at %d); opened: %d scenes %s; a scene set, the browser kept %s; closed by the key %s, "
                 "by a chip %s\n",
                 keyThere ? "there" : "NOT", keyBesideTitle ? "yes" : "NO", space.controlAt ("Presets").x, cards, opened ? "yes" : "NO", applied ? "yes" : "NO",
                 closed ? "yes" : "NO", chipCloses ? "yes" : "NO");
    CHECK (keyThere && keyBesideTitle && opened && applied && closed && chipCloses);

    // FX: the sound presets and the room presets, a key each, one browser at a time.
    e->showPage (4);
    settle (8);
    const bool fxKeys = fx.headerSaid().startsWith ("ALL LAYERS") && fx.controlForTests ("Sound presets") != nullptr && fx.controlForTests ("Room presets") != nullptr
                        && fx.controlForTests ("Sound Bell") == nullptr && fx.controlForTests ("Bead 0 1") != nullptr;
    click (fx.controlForTests ("Sound presets"));
    settle();
    const bool soundsOpen = fx.selection().browse == Browse::sounds && fx.controlForTests ("Sound Bell") != nullptr && fx.controlForTests ("Sound Choir") != nullptr
                            && fx.controlForTests ("Scope") != nullptr && fx.controlForTests ("Bead 0 1") == nullptr;
    click (fx.controlForTests ("Sound Bell"));
    settle();
    const bool bell = raw ("layer1StretchOn") > 0.5f && raw ("layer3ExciteOn") > 0.5f && fx.selection().sound == 1 && fx.selection().browse == Browse::sounds;
    click (fx.controlForTests ("Room presets"));
    settle();
    const bool roomsOpen = fx.selection().browse == Browse::rooms && fx.controlForTests ("Room Black hole") != nullptr && fx.controlForTests ("Sound Bell") == nullptr;
    click (fx.controlForTests ("Room Black hole"));
    settle();
    const bool hole = raw ("wellOn") > 0.5f && raw ("fogOn") > 0.5f && fx.selection().room == 5 && fx.selection().browse == Browse::rooms;
    click (fx.controlForTests ("Room presets"));
    settle();
    const bool fxClosed = fx.selection().browse == Browse::none && fx.controlForTests ("Bead 0 1") != nullptr && fx.controlForTests ("Room Black hole") == nullptr;
    fx.applySound (0);
    fx.applyRoom (0);
    settle();
    std::printf ("  FX: its two keys %s; the sounds opened %s, Bell set %s; the rooms opened in their place %s, Black hole set %s; closed %s\n", fxKeys ? "there" : "NOT",
                 soundsOpen ? "yes" : "NO", bell ? "yes" : "NO", roomsOpen ? "yes" : "NO", hole ? "yes" : "NO", fxClosed ? "yes" : "NO");
    CHECK (fxKeys && soundsOpen && bell && roomsOpen && hole && fxClosed);

    // A stroke across the beads: layers 1..4's stretch on in one press, off in another; a press
    // and release on one bead switches it once.
    bool strokeOn = false, strokeOff = false, pressOnce = false;
    {
        auto* b1 = fx.controlForTests ("Bead 0 1");
        auto* b4 = fx.controlForTests ("Bead 0 4");
        if (b1 != nullptr && b4 != nullptr)
        {
            const auto c = b1->getLocalBounds().getCentre().toFloat();
            const auto to = c + (b4->getBounds().getCentre() - b1->getBounds().getCentre()).toFloat();
            const auto stroke = [&] {
                b1->mouseDown (event (b1, c, c, left));
                b1->mouseDrag (event (b1, to, c, left));
                b1->mouseUp (event (b1, to, c, left.withoutMouseButtons()));
            };
            const auto count = [&] {
                int n = 0;
                for (int k = 1; k <= 4; ++k)
                    n += raw ("layer" + juce::String (k) + "StretchOn") > 0.5f ? 1 : 0;
                return n;
            };
            stroke();
            strokeOn = count() == 4 && raw ("layer5StretchOn") < 0.5f && raw ("layer1StripOn") < 0.5f;
            stroke();
            strokeOff = count() == 0;
            b1->mouseDown (event (b1, c, c, left));
            b1->mouseUp (event (b1, c, c, left.withoutMouseButtons()));
            pressOnce = raw ("layer1StretchOn") > 0.5f && count() == 1;
            b1->mouseDown (event (b1, c, c, left));
            b1->mouseUp (event (b1, c, c, left.withoutMouseButtons()));
            pressOnce = pressOnce && count() == 0;
        }
    }
    // The strip's M the same: layers 1..3 muted in one stroke, unmuted in another.
    bool muteStroke = false;
    if (auto* strip = fx.stripForTests())
    {
        const auto m1 = fx.chipPartForTests (0, 1).getCentre(), m3 = fx.chipPartForTests (2, 1).getCentre();
        const auto stroke = [&] {
            strip->mouseDown (event (strip, m1, m1, left));
            strip->mouseDrag (event (strip, m3, m1, left));
            strip->mouseUp (event (strip, m3, m1, left.withoutMouseButtons()));
        };
        stroke();
        const bool on = raw ("layer1Mute") > 0.5f && raw ("layer2Mute") > 0.5f && raw ("layer3Mute") > 0.5f && raw ("layer4Mute") < 0.5f
                        && fx.selection().kind == Kind::all;
        stroke();
        muteStroke = on && raw ("layer1Mute") < 0.5f && raw ("layer2Mute") < 0.5f && raw ("layer3Mute") < 0.5f;
    }
    std::printf ("  switches in one stroke: four beads on %s, off %s; a press on one switches it once %s; the strip's M across three chips %s\n",
                 strokeOn ? "yes" : "NO", strokeOff ? "yes" : "NO", pressOnce ? "yes" : "NO", muteStroke ? "yes" : "NO");
    CHECK (strokeOn && strokeOff && pressOnce && muteStroke);

    // Sixteen layers: each its own.
    const int before = p.getStatus().builds;
    setParameter (p, "layers", 16.0f);
    waitForBuilds (p, before + 1);
    for (int i = 0; i < 300 && p.getStatus().busy; ++i)
        waitForBuilds (p, p.getStatus().builds + 1);
    settle (10);
    const bool sixteen = p.getOverview() != nullptr && p.getOverview()->layers == 16;
    const bool params = raw ("layer16Mute") >= 0.0f && raw ("layer16Solo") >= 0.0f && raw ("layer16Pan") > -200.0f && p.getState().getParameter ("layer16Pan") != nullptr
                        && p.getState().getParameter ("layer16StretchOn") != nullptr && p.getState().getParameter ("layer9JumpOn") != nullptr
                        && p.getState().getParameter ("layer16Offset") == nullptr;
    const bool matrix = fx.controlForTests ("Bead 0 16") != nullptr && fx.controlForTests ("Bead 8 16") != nullptr && fx.controlForTests ("Column 16") != nullptr
                        && fx.controlAt ("Bead 0 16").x > fx.controlAt ("Bead 0 15").x + 12 && fx.controlAt ("Bead 0 16").x <= fx.getBounds().getRight()
                        && fx.controlAt ("Bead 0 1").x > fx.getBounds().getX() + 240      // (the names and the masters left of the beads)
                        && fx.controlAt ("Well on").y > fx.controlAt ("Bead 8 16").y + 20;  // (the room's objects under the matrix)
    click (fx.controlForTests ("Bead 0 16"));
    const bool bead16 = raw ("layer16StretchOn") > 0.5f && raw ("layer8StretchOn") < 0.5f;
    click (fx.controlForTests ("Bead 0 16"));
    setParameter (p, "layer16Motion", static_cast<float> (gss::Motion::swing));
    const bool motion16 = p.getShownMotion (15).kind == gss::Motion::swing && p.getShownMotion (14).kind != gss::Motion::swing;
    const auto chip16 = fx.chipArea (Kind::layer, 15);
    // (2026-11-14: sixteen chips in the column's one row: a light and a number each, inside the
    // rail, the objects' chips in the row under them; no room for M and S on them: those are in
    // the layer's title row)
    const bool chips = chip16.getWidth() >= 20 && chip16.getRight() <= fx.getBounds().getRight() && chip16.getX() > fx.chipArea (Kind::layer, 14).getX()
                       && fx.chipArea (Kind::well).getY() > chip16.getY() + 20 && fx.chipPartForTests (15, 1).isEmpty() && fx.chipPartForTests (15, 2).isEmpty();
    fx.select (Kind::layer, 15);
    settle();
    const bool page16 = fx.headerSaid().startsWith ("LAYER 16") && fx.controlForTests ("Sound presets") != nullptr;
    click (fx.controlForTests ("Mute"));
    bool mute16 = raw ("layer16Mute") > 0.5f && raw ("layer15Mute") < 0.5f;
    click (fx.controlForTests ("Mute"));
    mute16 = mute16 && raw ("layer16Mute") < 0.5f;
    fx.select (Kind::all);
    e->showPage (3);
    settle (8);
    const bool windows = space.controlForTests ("Layer 16 motion") != nullptr && space.controlForTests ("Layer 1 motion") != nullptr
                         && space.controlAt ("Layer 16 motion").x <= space.getBounds().getRight()
                         && space.controlAt ("Layer 16 motion").y > space.controlAt ("Layer 1 motion").y + 300  // (a list down the column, a row each)
                         && space.controlAt ("Layer 16 motion").y < space.getBounds().getBottom()
                         && ! space.chipArea (Kind::layer, 15).isEmpty();
    setParameter (p, "layer16Motion", 0.0f);
    std::printf ("  sixteen layers: analysed %s; layer 16's parameters %s; FX's matrix 16 columns %s (bead 16 at x %d, the room's from %d); its bead switches its own %s; "
                 "its motion its own %s; chips %s (%d px), Mute in its title row %s; its page %s; SPACE's list down the column %s\n",
                 sixteen ? "yes" : "NO", params ? "there" : "NOT", matrix ? "yes" : "NO", fx.controlAt ("Bead 0 16").x, fx.controlAt ("Well on").x, bead16 ? "yes" : "NO",
                 motion16 ? "yes" : "NO", chips ? "yes" : "NO", chip16.getWidth(), mute16 ? "yes" : "NO", page16 ? "yes" : "NO", windows ? "yes" : "NO");
    CHECK (sixteen && params && matrix && bead16 && motion16 && chips && mute16 && page16 && windows);

    // Classic: a motion's window no longer the chosen one shows so by itself.
    setParameter (p, "layerMode", 1.0f);
    for (int i = 0; i < 300 && p.getStatus().busy; ++i)
        waitForBuilds (p, p.getStatus().builds + 1);
    settle (10);
    setParameter (p, "wholeMotion", 1.0f);
    settle (6);
    auto* orbit = dynamic_cast<gssui::Widget*> (space.controlForTests ("ORBIT"));
    const juce::String lit = orbit != nullptr ? orbit->shownForTests() : juce::String();
    setParameter (p, "wholeMotion", 2.0f);
    settle (6);
    orbit = dynamic_cast<gssui::Widget*> (space.controlForTests ("ORBIT"));
    auto* swing = dynamic_cast<gssui::Widget*> (space.controlForTests ("SWING"));
    const bool wentDark = orbit != nullptr && swing != nullptr && lit.isNotEmpty() && orbit->shownForTests() != lit && swing->shownForTests() == lit.replace ("Orbit", "Swing");
    const bool classicKey = space.headerSaid().startsWith ("WHOLE SOUND") && space.controlForTests ("Presets") != nullptr;
    std::printf ("  Classic: the window left goes dark by itself %s ('%s' then '%s'); its Presets key %s\n", wentDark ? "yes" : "NO", lit.toRawUTF8(),
                 orbit != nullptr ? orbit->shownForTests().toRawUTF8() : "", classicKey ? "there" : "NOT");
    CHECK (wentDark && classicKey);
    setParameter (p, "layerMode", 0.0f);
}

// The room's motions (2026-11-08, docs/art/space_motion.html): every layer swinging, a note held
// through the plug-in, the engines' notes into the room as the editor takes them. The handle
// (the cloud's spot) stays where the cloud is placed while its light goes where the swing has
// it: right, then left; free, a second note joins the first's light (one light where it has
// got to); retrig, it starts from its place again, the first fading where it was. The path's
// beads drawn, the motes born and moving with the light; what a frame costs (all eight layers
// lit by two notes, the software renderer).
void testSpaceMotion()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    for (int k = 0; k < 8; ++k)
    {
        const juce::String id = "layer" + juce::String (k + 1);
        setParameter (p, (id + "Motion").toRawUTF8(), static_cast<float> (gss::Motion::swing));
        setParameter (p, (id + "MotionAmount").toRawUTF8(), 100.0f);
        setParameter (p, (id + "Clock").toRawUTF8(), static_cast<float> (gss::MotionClock::free));
        setParameter (p, (id + "Spread").toRawUTF8(), 15.0f);
    }
    waitForBuilds (p, 1);
    gssui::SpaceView room;
    room.setBounds (0, 0, 1152, 582);
    gssui::SpaceView::Model model;
    const auto o = p.getOverview (0);
    model.layers = o != nullptr ? std::min (o->layers, gssui::SpaceView::maxLayers) : 0;
    for (int k = 0; k < gssui::SpaceView::maxLayers; ++k)
    {
        model.layer[static_cast<std::size_t> (k)] = { 0.0f, 0.0f, 0.15f };
        model.motion[static_cast<std::size_t> (k)] = p.getShownMotion (k);
    }
    room.setModel (model);
    std::array<float, gssui::SpaceView::maxLayers> lit {};
    lit.fill (0.8f);
    juce::AudioBuffer<float> buffer (2, block);
    double now = 1000.0;
    // (blocks played, the room stepped as the editor's frames: the notes taken each block)
    const auto play = [&] (double seconds, const std::vector<std::pair<double, int>>& events) {
        const int blocks = static_cast<int> (seconds * rate) / block;
        for (int b = 0; b < blocks; ++b)
        {
            juce::MidiBuffer midi;
            for (const auto& [at, key] : events)
                if (static_cast<int> (at * rate) / block == b)
                    midi.addEvent (key > 0 ? on (key) : juce::MidiMessage::noteOff (1, -key), 0);
            p.processBlock (buffer, midi);
            now += block / rate;
            const auto notes = p.getNoteMotions();
            room.setLight (lit, 0.0f, 0.0f);
            room.setNotes (notes.note.data(), notes.count, now);
            room.step (now);
        }
    };
    // A note held 1.2 s: the swing (4.8 s) a quarter on, right; the handle where it was put.
    play (1.2, { { 0.0, 57 } });
    float x1 = 0.0f, z1 = 0.0f, x2 = 0.0f, z2 = 0.0f;
    const bool litRight = room.lightPlace (0, x1, z1);
    const auto handle = room.spotOf (0);
    bool onRing = true;
    const int grabbed = room.cloudAt (handle, onRing);
    const int motesThen = room.motesShown();
    play (2.4, {});
    const bool litLeft = room.lightPlace (0, x2, z2);
    std::printf ("  room motion: free swing held: the light at x %+.2f at 1.2 s, %+.2f at 3.6 s; the handle grabbed where it was put: %d (%s); %d motes\n",
                 static_cast<double> (x1), static_cast<double> (x2), grabbed, onRing ? "ring" : "spot", motesThen);
    CHECK (litRight && x1 > 0.6f && litLeft && x2 < -0.6f && grabbed == 0 && ! onRing && motesThen > 20);
    // Free: a second note joins the first's light (one light, where the swing has got to).
    play (0.4, { { 0.0, -57 }, { 0.05, 60 } });
    float x3 = 0.0f, z3 = 0.0f;
    room.lightPlace (0, x3, z3);
    play (0.6, { { 0.0, -60 } });
    // Retrig: from its place again with the new note (the old one's light fading where it was).
    for (int k = 0; k < 8; ++k)
        setParameter (p, ("layer" + juce::String (k + 1) + "Clock").toRawUTF8(), static_cast<float> (gss::MotionClock::retrig));
    play (1.2, { { 0.0, 57 } });
    play (0.3, { { 0.0, -57 }, { 0.02, 60 } });
    float xr = 0.0f, zr = 0.0f;
    room.lightPlace (0, xr, zr);
    std::printf ("  room motion: free, the second note's light at x %+.2f (the swing there); retrig, the new note's at x %+.2f (from its place)\n",
                 static_cast<double> (x3), static_cast<double> (xr));
    CHECK (x3 < -0.4f && std::abs (xr) < 0.5f);
    // Its frames (the software renderer): eight layers lit by two notes, the motes in them.
    play (0.1, { { 0.0, 57 }, { 0.02, 64 } });
    const auto frameCost = [&] (juce::Image& frame, bool spread) {
        // (spread: the layers apart, as a scene puts them; else all in one place)
        for (int k = 0; k < gssui::SpaceView::maxLayers; ++k)
            model.layer[static_cast<std::size_t> (k)].x = spread ? -0.7f + 0.2f * static_cast<float> (k) : 0.0f;
        room.setModel (model);
        double painting = 0.0;
        constexpr int frames = 40;
        for (int i = 0; i < frames; ++i)
        {
            play (1.0 / 60.0, {});
            frame.clear (frame.getBounds());
            const double began = juce::Time::getMillisecondCounterHiRes();
            {
                juce::Graphics g (frame);
                room.paint (g);
            }
            painting += juce::Time::getMillisecondCounterHiRes() - began;
        }
        return painting / frames;
    };
    juce::Image frame (juce::Image::ARGB, 1152, 582, true), soft (juce::Image::ARGB, 1152, 582, true, juce::SoftwareImageType());
    const double nativeStacked = frameCost (frame, false), nativeApart = frameCost (frame, true);
    const double softStacked = frameCost (soft, false), softApart = frameCost (soft, true);
    std::printf ("  room motion: a frame (%d layers lit by two notes, %d motes) in %.2f ms stacked, %.2f apart (the native renderer); %.2f, %.2f (software)\n",
                 model.layers, room.motesShown(), nativeStacked, nativeApart, softStacked, softApart);
    CHECK (softApart < 25.0 && nativeApart < 25.0 && room.motesShown() > 0);
    if (const auto dir = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getParentDirectory(); dir.isDirectory())
    {
        juce::FileOutputStream out (dir.getChildFile ("space_motion_frame.png"));
        if (out.openedOk())
        {
            out.setPosition (0);
            out.truncate();
            juce::PNGImageFormat().writeImageToStream (frame, out);
        }
    }
    p.releaseResources();
}

// The room drawn by the GPU (2026-11-10, docs/UI_REVIEW_2026-11-10.md; RoomLight.h): without the
// GPU, nothing handed over (the software room as it was); with it, its lights as cones, its motes
// and its floor's beads, the component no longer drawing the light itself; the software room
// forced (look 0): nothing handed over again.
void testRoomLooks()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    const float places[6][3] { { -0.62f, 0.25f, 0.30f }, { -0.22f, 0.50f, 0.22f }, { 0.30f, 0.32f, 0.28f }, { -0.48f, 0.70f, 0.22f }, { 0.55f, 0.62f, 0.24f }, { 0.12f, 0.85f, 0.30f } };
    gssui::SpaceView room;
    room.setBounds (0, 0, 1150, 388);
    gssui::SpaceView::Model model;
    const auto o = p.getOverview (0);
    model.layers = o != nullptr ? std::min (o->layers, 6) : 0;
    for (int k = 0; k < 6; ++k)
        model.layer[static_cast<std::size_t> (k)] = { places[k][0], places[k][1], places[k][2] };
    room.setModel (model);
    std::array<float, gssui::SpaceView::maxLayers> lit {};
    juce::AudioBuffer<float> buffer (2, block);
    double now = 1000.0;
    const auto play = [&] (double seconds, bool noteOn) {
        const int blocks = static_cast<int> (seconds * rate) / block;
        for (int b = 0; b < blocks; ++b)
        {
            juce::MidiBuffer midi;
            if (noteOn && b == 0)
                midi.addEvent (on (57), 0);
            p.processBlock (buffer, midi);
            now += block / rate;
            for (int k = 0; k < 6; ++k)
                lit[static_cast<std::size_t> (k)] = 0.65f + 0.25f * static_cast<float> (std::sin (now * 1.7 + k * 1.3));
            const auto notes = p.getNoteMotions();
            room.setLight (lit, 0.0f, 0.0f);
            room.setNotes (notes.note.data(), notes.count, now);
            room.step (now);
        }
    };
    const auto brightPixels = [&room] {
        const auto shot = room.createComponentSnapshot (room.getLocalBounds(), true, 1.0f);
        int bright = 0;
        for (int y = 0; y < shot.getHeight(); y += 2)
            for (int x = 0; x < shot.getWidth(); x += 2)
            {
                const auto c = shot.getPixelAt (x, y);
                bright += c.getBrightness() * c.getFloatAlpha() > 0.16f ? 1 : 0;
            }
        return bright;
    };
    play (1.0, true);
    const int softwareLit = brightPixels();
    // A look chosen, no GPU: nothing handed over.
    room.setRoomLook (1);
    gssvis::RoomLight none;
    room.exportRoom (none, { 25.0f, 58.0f });
    // The GPU: the cones, the motes, the floor; the component drawing no light of its own.
    room.setGpu (true);
    play (0.3, false);
    gssvis::RoomLight handed;
    room.exportRoom (handed, { 25.0f, 58.0f });
    const int gpuLit = brightPixels();
    const bool placed = ! handed.cones.empty() && handed.area == juce::Rectangle<float> (25.0f, 58.0f, 1150.0f, 388.0f) && handed.cones.front().apex.y < handed.cones.front().centre.y
                        && handed.cones.front().centre.x > 25.0f && handed.cones.front().centre.x < 1175.0f;
    room.setRoomLook (0);
    gssvis::RoomLight forced;
    room.exportRoom (forced, {});
    const int forcedLit = brightPixels();
    room.setRoomLook (1);
    room.setGpu (false);
    std::printf ("  room on the GPU: no GPU: look %d handed over; GPU: %d cones, %d motes, %d floor beads (look %d); the software room's light %d px, with the GPU's %d; "
                 "forced to software: look %d, %d px\n",
                 none.look, static_cast<int> (handed.cones.size()), static_cast<int> (handed.motes.size()), handed.floor != nullptr ? static_cast<int> (handed.floor->size()) : 0,
                 handed.look, softwareLit, gpuLit, forced.look, forcedLit);
    CHECK (none.look == 0 && none.cones.empty() && none.motes.empty());
    CHECK (handed.look == 1 && placed && ! handed.motes.empty() && handed.floor != nullptr && handed.floor->size() > 500);
    CHECK (handed.dots.size() >= 6);  // (step 2: at least each layer's spot, as the GPU's beads)
    CHECK (gpuLit < softwareLit / 2);
    CHECK (forced.look == 0 && forcedLit > 4 * gpuLit);  // (its own light again; no background of its own over the GPU)
    p.releaseResources();
}

// The room's looks on the GPU (2026-11-10), by name only (it opens a window): the SPACE page with
// six layers placed and moving, a note held; each look's frame saved (gss_roomgpu_<look>.png in
// the temp folder: 0 the software room, 1 the GPU's); with
// GSS_ROOM_FRAMES set, each look's frames (30 a second, 3 s, gss_roomgpu_<look>_<frame>.png).
void testRoomGpuShots()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    if (e == nullptr)
        return;
    juce::DocumentWindow window ("gss room GPU shots", juce::Colours::black, 0);
    window.setUsingNativeTitleBar (true);
    window.setContentNonOwned (editor.get(), true);
    window.setVisible (true);
    Player play { p, {}, {} };
    const auto pump = [&] (double seconds) {
        const double until = juce::Time::getMillisecondCounterHiRes() + seconds * 1000.0;
        while (juce::Time::getMillisecondCounterHiRes() < until)
        {
            play.run (1);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (4);
        }
    };
    const auto shot = [&] (const juce::String& name, juce::Rectangle<int> crop) {
        juce::Image s;
        if (e->gpuViewActive())
        {
            e->requestGpuSnapshot();
            for (int i = 0; i < 100 && ! e->takeGpuSnapshot (s); ++i)
                pump (0.01);
        }
        const float scale = s.isValid() ? static_cast<float> (s.getWidth()) / static_cast<float> (std::max (1, editor->getWidth())) : 1.0f;
        const auto ui = editor->createComponentSnapshot (editor->getLocalBounds(), true, scale);
        juce::Image full (juce::Image::ARGB, ui.getWidth(), ui.getHeight(), true, juce::SoftwareImageType());
        {
            juce::Graphics g (full);
            if (s.isValid())
                g.drawImageAt (s.convertedToFormat (juce::Image::ARGB), 0, 0);
            g.drawImageAt (ui.convertedToFormat (juce::Image::ARGB), 0, 0);
        }
        const auto out = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_roomgpu_" + name + ".png");
        out.deleteFile();
        juce::FileOutputStream stream (out);
        juce::PNGImageFormat().writeImageToStream (crop.isEmpty() ? full : full.getClippedImage ((crop.toFloat() * scale).toNearestInt()), stream);
    };
    pump (1.0);
    const float places[6][3] { { -62, 25, 30 }, { -22, 50, 22 }, { 30, 32, 28 }, { -48, 70, 22 }, { 55, 62, 24 }, { 12, 85, 30 } };
    const int motions[6][2] { { 2, 50 }, { 0, 0 }, { 1, 45 }, { 4, 60 }, { 0, 0 }, { 3, 60 } };
    for (int k = 0; k < 6; ++k)
    {
        const juce::String id = "layer" + juce::String (k + 1);
        setParameter (p, (id + "Pan").toRawUTF8(), places[k][0]);
        setParameter (p, (id + "Distance").toRawUTF8(), places[k][1]);
        setParameter (p, (id + "Spread").toRawUTF8(), places[k][2]);
        setParameter (p, (id + "Motion").toRawUTF8(), static_cast<float> (motions[k][0]));
        setParameter (p, (id + "MotionAmount").toRawUTF8(), static_cast<float> (motions[k][1]));
        setParameter (p, (id + "Clock").toRawUTF8(), 2.0f);
    }
    e->showPage (3);
    play.run (1, { { 0, on (57) } });
    pump (1.2);
    const bool frames = juce::SystemStats::getEnvironmentVariable ("GSS_ROOM_FRAMES", {}).isNotEmpty();
    auto& room = e->spaceView();
    const auto area = room.getBoundsInParent();  // (its place in the content: the editor at its base size here)
    for (int look = 0; look < 2; ++look)
    {
        room.setRoomLook (look);
        play.run (1, { { 0, off (57) } });
        play.run (1, { { 0, on (57) } });
        pump (0.8);
        shot (juce::String (look), {});
        if (frames)
            for (int f = 0; f < 90; ++f)
            {
                shot (juce::String (look) + "_" + juce::String (f).paddedLeft ('0', 3), area);
                pump (1.0 / 30.0);
            }
    }
    // (step 2) FX with the room's objects: the well, the fog, the strings, the panes.
    for (const char* id : { "wellOn", "fogOn", "stringsOn", "glass1On", "glass2On", "glass3On", "layer1StretchOn", "layer3PrismOn" })
        setParameter (p, id, 1.0f);
    e->showPage (4);
    for (int look = 0; look < 2; ++look)
    {
        room.setRoomLook (look);
        play.run (1, { { 0, off (57) } });
        play.run (1, { { 0, on (57) } });
        pump (1.0);
        shot ("fx_" + juce::String (look), {});
        if (frames)
            for (int f = 0; f < 90; ++f)
            {
                shot ("fx_" + juce::String (look) + "_" + juce::String (f).paddedLeft ('0', 3), area);
                pump (1.0 / 30.0);
            }
    }
    room.setRoomLook (0);
    std::printf ("  room GPU shots: GPU %s; the picture's quality %d\n", e->gpuViewActive() ? "on" : "off", 0);
    play.run (1, { { 0, off (57) } });
    window.clearContentComponent();
}

// The room's objects (2026-11-08, stage 5e; docs/art/space_objects.html, approved): SPACE's other
// view (its OBJECTS section; the room shared), the objects dragged in the room: the well's centre
// moved, a pane's ring widened, the strings' line pulled nearer, a double click back where it
// started; a column's head switching its object off and on again (its amount kept). Then played
// through the plug-in: layers inside a pane light it, at the strings' depth set them ringing, deep
// in the fog leave its afterglows, near the well light it; what a frame costs with them all.
void testSpaceObjectsView()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    const auto raw = [&p] (const char* id) { return p.getState().getRawParameterValue (id)->load(); };
    for (const auto& [id, v] : std::vector<std::pair<const char*, float>> { { "wellAmount", 80.0f }, { "wellX", 50.0f }, { "wellDistance", 60.0f },
                                                                           { "wellSize", 30.0f }, { "glass1Amount", 80.0f }, { "glass1X", -50.0f },
                                                                           { "glass1Distance", 30.0f }, { "glass1Size", 25.0f }, { "stringsAmount", 80.0f },
                                                                           { "stringsDistance", 70.0f }, { "fogAmount", 60.0f }, { "wellOn", 1.0f },
                                                                           { "glass1On", 1.0f }, { "stringsOn", 1.0f }, { "fogOn", 1.0f } })
        setParameter (p, id, v);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    if (e == nullptr)
        return;
    e->showPage (4);
    for (int i = 0; i < 40; ++i)
        e->refreshNow();
    auto& room = e->spaceView();
    const bool shown = room.isVisible() && ! e->windowsShown() && e->objectsSectionShown();
    auto source = juce::Desktop::getInstance().getMainMouseSource();
    const auto left = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier);
    const auto event = [&] (juce::Point<float> at, juce::Point<float> down, juce::ModifierKeys mods, int clicks = 1) {
        return juce::MouseEvent (source, at, mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &room, &room, juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(),
                                 clicks, at != down);
    };
    const auto drag = [&] (juce::Point<float> from, juce::Point<float> by) {
        room.mouseDown (event (from, from, left));
        room.mouseDrag (event (from + by, from, left));
        room.mouseUp (event (from + by, from, left.withoutMouseButtons()));
        e->refreshNow();
    };
    // The well's centre dragged right: further right.
    bool ring = true;
    const auto well = room.objectSpot (gssui::SpaceView::wellObject);
    const int wellFound = room.objectAt (well, ring);
    const bool wellSpot = ! ring;
    drag (well, { 80.0f, 0.0f });
    const float wellX = raw ("wellX");
    // Glass 1's ring pulled out at its front: wider.
    const auto front = room.objectRing (gssui::SpaceView::paneObject);
    const int paneFound = room.objectAt (front, ring);
    const bool paneRing = ring;
    drag (front, { 0.0f, 30.0f });
    const float paneSize = raw ("glass1Size");
    // The strings' line pulled down the floor: nearer.
    const auto line = room.objectSpot (gssui::SpaceView::stringsObject);
    const int stringsFound = room.objectAt (line, ring);
    drag (line, { 0.0f, 25.0f });
    const float stringsZ = raw ("stringsDistance");
    // A double click on the well: back where it starts.
    const auto wellNow = room.objectSpot (gssui::SpaceView::wellObject);
    room.mouseDoubleClick (event (wellNow, wellNow, left, 2));
    const bool wellBack = raw ("wellX") == 50.0f && raw ("wellDistance") == 50.0f && raw ("wellSize") == 40.0f;
    // Its switch (2026-11-09): the fog off (its amount kept), on again as it was.
    e->toggleObjectForTests (1);
    const float fogOff = raw ("fogOn"), fogKept = raw ("fogAmount");
    e->toggleObjectForTests (1);
    const float fogOn = raw ("fogAmount") * raw ("fogOn");
    {
        // (the editor as it shows SPACE's objects, for a look)
        e->refreshNow();
        const juce::Image image = e->createComponentSnapshot (e->getLocalBounds(), true, 1.0f);
        const auto snapshot = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("editor_snapshot_objects.png");
        snapshot.deleteFile();
        juce::FileOutputStream out (snapshot);
        if (out.openedOk())
            juce::PNGImageFormat().writeImageToStream (image, out);
    }
    e->showPage (0);
    for (int i = 0; i < 40; ++i)
        e->refreshNow();
    const auto objectsView = gsslayout::pageSections (4, 0);
    std::printf ("  SPACE objects: the view shown %s (its section %.0f px); the well found %d (%s), dragged to x %.1f %%; glass 1's ring %d (%s): size %.1f %%; "
                 "the strings' line %d: distance %.1f %%; double click: the well %s; the fog's head: %.0f %% -> %.0f %%; back on MAIN the windows %s\n",
                 shown ? "yes" : "NO", objectsView.empty() ? 0.0 : static_cast<double> (objectsView[0].open), wellFound, wellSpot ? "spot" : "ring", wellX, paneFound,
                 paneRing ? "ring" : "spot", paneSize, stringsFound, stringsZ, wellBack ? "back" : "NOT back", fogOff, fogOn, e->windowsShown() ? "shown" : "NOT shown");
    CHECK (shown && objectsView.size() == 1 && wellFound == gssui::SpaceView::wellObject && wellSpot && wellX > 60.0f);
    CHECK (paneFound == gssui::SpaceView::paneObject && paneRing && paneSize > 30.0f && stringsFound == gssui::SpaceView::stringsObject && stringsZ < 66.0f);
    CHECK (wellBack && fogOff == 0.0f && std::abs (fogKept - 60.0f) < 0.01f && std::abs (fogOn - 60.0f) < 0.01f && e->windowsShown());
    editor.reset();

    // Played: the layers in glass 1, at the strings' depth and deep in the fog (even), or by the well (odd).
    gssui::SpaceView view;
    view.setBounds (0, 0, 1152, 582);
    view.setFxPage (true);  // (the objects as FX shows them)
    gssui::SpaceView::Model model;
    const auto o = p.getOverview (0);
    model.layers = o != nullptr ? std::min (o->layers, gssui::SpaceView::maxLayers) : 0;
    for (int k = 0; k < gssui::SpaceView::maxLayers; ++k)
        model.layer[static_cast<std::size_t> (k)] = k % 2 == 0 ? gss::GrainPlace { -0.5f, 0.7f, 0.1f } : gss::GrainPlace { 0.5f, 0.5f, 0.1f };
    model.room.panes[0] = { 0.8f, -0.5f, 0.7f, 0.3f, gss::GlassColour::i };
    model.room.panes[1] = { 0.8f, 0.0f, 0.2f, 0.2f, gss::GlassColour::chord };
    model.room.strings = { 0.9f, 0.7f, gss::StringTuning::key, 0.5f };
    model.room.fog = { 0.8f, 0.5f, 0.5f };
    model.well = { 0.8f, 0.5f, 0.5f, 0.3f };
    {
        const gss::Key key = p.targetKey();
        model.keyPcs = 0;
        for (int pc = 0; pc < 12; ++pc)
            if (key.contains (pc))
                model.keyPcs = static_cast<std::uint16_t> (model.keyPcs | (1u << pc));
    }
    view.setModel (model);
    std::array<float, gssui::SpaceView::maxLayers> lit {};
    lit.fill (0.8f);
    juce::AudioBuffer<float> buffer (2, block);
    double now = 2000.0;
    // (each object alone, then all: what a frame costs with it)
    const auto costOf = [&] (const gssui::SpaceView::Model& with) {
        view.setModel (with);
        juce::Image img (juce::Image::ARGB, 1152, 582, true, juce::SoftwareImageType());
        double ms = 0.0;
        for (int i = 0; i < 20; ++i)
        {
            img.clear (img.getBounds());
            const double began = juce::Time::getMillisecondCounterHiRes();
            {
                juce::Graphics g (img);
                view.paint (g);
            }
            ms += juce::Time::getMillisecondCounterHiRes() - began;
        }
        view.setModel (model);
        return ms / 20.0;
    };
    const auto play = [&] (double seconds, const std::vector<std::pair<double, int>>& events) {
        const int blocks = static_cast<int> (seconds * rate) / block;
        for (int b = 0; b < blocks; ++b)
        {
            juce::MidiBuffer midi;
            for (const auto& [at, key] : events)
                if (static_cast<int> (at * rate) / block == b)
                    midi.addEvent (key > 0 ? on (key) : juce::MidiMessage::noteOff (1, -key), 0);
            p.processBlock (buffer, midi);
            now += block / rate;
            const auto notes = p.getNoteMotions();
            view.setLight (lit, 0.0f, 0.0f);
            view.setNotes (notes.note.data(), notes.count, now);
            view.step (now);
        }
    };
    play (1.5, { { 0.0, 57 } });
    const float pane = view.objectLight (gssui::SpaceView::paneObject), nearWell = view.objectLight (gssui::SpaceView::wellObject);
    const float strings = view.stringsRinging(), fog = view.objectLight (gssui::SpaceView::fogObject), emptyPane = view.objectLight (gssui::SpaceView::paneObject + 1);
    const int glows = view.fogGlows();
    std::printf ("  SPACE objects lit: glass 1 %.2f (glass 2, nothing in it, %.2f); the well %.2f; the strings ringing %.2f; the fog %.2f, %d afterglows\n",
                 static_cast<double> (pane), static_cast<double> (emptyPane), static_cast<double> (nearWell), static_cast<double> (strings), static_cast<double> (fog), glows);
    CHECK (pane > 0.1f && emptyPane < 0.02f && nearWell > 0.1f && strings > 0.05f && fog > 0.1f && glows > 0);
    // Its frames with them all (the software renderer), and after the note: the light dying away.
    juce::Image soft (juce::Image::ARGB, 1152, 582, true, juce::SoftwareImageType());
    double painting = 0.0;
    constexpr int frames = 40;
    for (int i = 0; i < frames; ++i)
    {
        play (1.0 / 60.0, {});
        soft.clear (soft.getBounds());
        const double began = juce::Time::getMillisecondCounterHiRes();
        {
            juce::Graphics g (soft);
            view.paint (g);
        }
        painting += juce::Time::getMillisecondCounterHiRes() - began;
    }
    if (const auto dir = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getParentDirectory(); dir.isDirectory())
    {
        juce::FileOutputStream out (dir.getChildFile ("space_objects_frame.png"));
        if (out.openedOk())
        {
            out.setPosition (0);
            out.truncate();
            juce::PNGImageFormat().writeImageToStream (soft, out);
        }
    }
    {
        gssui::SpaceView::Model none = model, fogOnly = model, stringsOnly = model, panesOnly = model, wellOnly = model;
        none.room = {};
        none.well = {};
        fogOnly.room.strings = {};
        fogOnly.room.panes = {};
        fogOnly.well = {};
        stringsOnly.room.fog = {};
        stringsOnly.room.panes = {};
        stringsOnly.well = {};
        panesOnly.room.fog = {};
        panesOnly.room.strings = {};
        panesOnly.well = {};
        wellOnly.room = {};
        std::printf ("  SPACE objects: a frame (software) with none %.2f ms; the fog alone %.2f; the strings %.2f; the panes %.2f; the well %.2f; all %.2f\n",
                     costOf (none), costOf (fogOnly), costOf (stringsOnly), costOf (panesOnly), costOf (wellOnly), costOf (model));
    }
    // Three notes held (a light per note per cloud: the fog's haze per light as drawn).
    play (0.3, { { 0.0, 60 }, { 0.05, 64 } });
    double chordPainting = 0.0;
    for (int i = 0; i < frames; ++i)
    {
        play (1.0 / 60.0, {});
        soft.clear (soft.getBounds());
        const double began = juce::Time::getMillisecondCounterHiRes();
        {
            juce::Graphics g (soft);
            view.paint (g);
        }
        chordPainting += juce::Time::getMillisecondCounterHiRes() - began;
    }
    std::printf ("  SPACE objects: three notes held, a frame in %.2f ms (software)\n", chordPainting / frames);
    CHECK (chordPainting / frames < 25.0);
    lit.fill (0.0f);
    play (6.0, { { 0.0, -57 }, { 0.0, -60 }, { 0.0, -64 } });
    const float paneAfter = view.objectLight (gssui::SpaceView::paneObject), stringsAfter = view.stringsRinging();
    std::printf ("  SPACE objects: a frame with them all in %.2f ms (software); 6 s after the note: glass 1 %.3f, the strings %.3f, %d afterglows\n",
                 painting / frames, static_cast<double> (paneAfter), static_cast<double> (stringsAfter), view.fogGlows());
    CHECK (painting / frames < 25.0 && paneAfter < 0.01f && stringsAfter < pane);
    p.releaseResources();
}

// The motions' clocks through the plug-in (2026-11-08): every layer swinging at 100 %, the host
// playing from 1.2 s into the song (the swing, 4.8 s, by then furthest right). Free, a note there
// starts hard right (the song's time); retrig, from the middle; the host stopped, free runs on
// its own (not from the song).
struct SongHead : juce::AudioPlayHead
{
    double seconds = 0.0;
    bool playing = true;
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setIsPlaying (playing);
        info.setTimeInSeconds (seconds);
        info.setBpm (120.0);
        info.setPpqPosition (seconds * 2.0);
        return info;
    }
};

void testMotionClock()
{
    const double rate = 48000.0;
    const int n = static_cast<int> (3.0 * rate);
    juce::AudioBuffer<float> mono (2, n);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / rate;
        const auto v = static_cast<float> (0.2 * std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * t)
                                           + 0.1 * std::sin (2.0 * juce::MathConstants<double>::pi * 1760.0 * t));
        mono.setSample (0, i, v);
        mono.setSample (1, i, v);
    }
    const auto side = [&] (int clock, bool playing) {
        GssAudioProcessor p;
        prepare (p, rate);
        p.loadSampleForTests (mono, rate, "mono");
        CHECK (waitForBuilds (p, 1));
        setParameter (p, "shape", 0.3f);
        setParameter (p, "fixedSeed", 1.0f);
        for (int k = 0; k < 8; ++k)
        {
            const juce::String id = "layer" + juce::String (k + 1);
            setParameter (p, (id + "Motion").toRawUTF8(), static_cast<float> (gss::Motion::swing));
            setParameter (p, (id + "MotionAmount").toRawUTF8(), 100.0f);
            setParameter (p, (id + "Clock").toRawUTF8(), static_cast<float> (clock));
        }
        waitForBuilds (p, 1);
        SongHead head;
        head.seconds = 1.2;
        head.playing = playing;
        p.setPlayHead (&head);
        std::vector<float> left, right;
        juce::AudioBuffer<float> buffer (2, block);
        const int blocks = static_cast<int> (0.4 * rate) / block;
        for (int b = 0; b < blocks; ++b)
        {
            juce::MidiBuffer midi;
            if (b == 0)
                midi.addEvent (on (57), 0);
            p.processBlock (buffer, midi);
            left.insert (left.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + block);
            right.insert (right.end(), buffer.getReadPointer (1), buffer.getReadPointer (1) + block);
            head.seconds += block / rate;
        }
        p.setPlayHead (nullptr);
        double l = 0.0, r = 0.0;
        for (std::size_t i = static_cast<std::size_t> (0.05 * rate) + static_cast<std::size_t> (p.getLatencySamples()); i < left.size(); ++i)
        {
            l += static_cast<double> (left[i]) * left[i];
            r += static_cast<double> (right[i]) * right[i];
        }
        return 10.0 * std::log10 ((l + 1e-20) / (r + 1e-20));
    };
    const double running = side (2, true), retrig = side (1, true), stopped = side (2, false), automatic = side (0, true);
    std::printf ("  motion clocks: a note 1.2 s into the song, swinging: free L-R %+.1f dB, auto %+.1f, retrig %+.1f; the host stopped, free %+.1f\n",
                 running, automatic, retrig, stopped);
    CHECK (running < -10.0 && std::abs (automatic - running) < 0.5 && retrig > -6.0 && stopped > -6.0);

    // A project or preset from before the clocks (2026-11-08 review) keeps every cloud's movement
    // starting with each note (Retrig); a new one is Auto.
    GssAudioProcessor fresh;
    const auto clockOf = [] (GssAudioProcessor& q, const juce::String& id) { return q.getState().getRawParameterValue (id)->load(); };
    bool autoNew = clockOf (fresh, "wholeClock") == 0.0f;
    auto xml = fresh.getState().copyState().createXml();
    std::vector<juce::XmlElement*> clocks;
    for (auto* e : xml->getChildIterator())
        if (e->getStringAttribute ("id").endsWith ("Clock"))
            clocks.push_back (e);
    for (auto* e : clocks)
        xml->removeChildElement (e, true);
    juce::MemoryBlock old;
    juce::AudioProcessor::copyXmlToBinary (*xml, old);
    GssAudioProcessor reopened;
    reopened.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
    const juce::File preset = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_old_clock_preset.gsspreset");
    preset.replaceWithData (old.getData(), old.getSize());
    GssAudioProcessor withPreset;
    juce::String error;
    const bool presetLoaded = withPreset.loadPreset (preset, error);
    preset.deleteFile();
    bool keptRetrig = clocks.size() == 17 && clockOf (reopened, "wholeClock") == 1.0f && clockOf (withPreset, "wholeClock") == 1.0f;
    for (int k = 1; k <= 8; ++k)
    {
        const juce::String id = "layer" + juce::String (k) + "Clock";
        autoNew = autoNew && clockOf (fresh, id) == 0.0f;
        keptRetrig = keptRetrig && clockOf (reopened, id) == 1.0f && clockOf (withPreset, id) == 1.0f;
    }
    std::printf ("  motion clocks: a new instance %s; a project and a preset from before them (%d clocks taken out) %s\n", autoNew ? "Auto" : "NOT AUTO",
                 static_cast<int> (clocks.size()), keptRetrig && presetLoaded ? "Retrig, as they were" : "NOT RETRIG");
    CHECK (autoNew && presetLoaded && keptRetrig);
}

// Motion through the plug-in's own parameters (2026-11-07: "I can hardly hear it"): a mono
// sound held 6 s, every layer given each motion at 50 % and 100 %, the left-right balance in
// quarter seconds (its range) and the level against no motion.
// The material through the plug-in (stage 5c): every layer's excite, stretch (in key, free) and
// strip change what is heard at grain shape 0.3 (the grains) and 0.8 (the tiles), each its own way;
// off, the render is the default's exactly; a project from before the material's controls loads
// with them off; the PROCESSING summary names what is set.
void testMaterialParams()
{
    const double rate = 48000.0;
    const int n = static_cast<int> (6.0 * rate);
    juce::AudioBuffer<float> tone (2, n);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / rate;
        double v = 0.0;
        for (int h = 1; h <= 6; ++h)
            v += 0.12 / h * std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * h * t);
        tone.setSample (0, i, static_cast<float> (v));
        tone.setSample (1, i, static_cast<float> (v));
    }
    const auto render = [&] (float shape, const std::function<void (GssAudioProcessor&)>& set) {
        GssAudioProcessor p;
        prepare (p, rate);
        p.setNonRealtime (true);  // (offline: every note in time, so equal settings sound equal whatever else the machine does)
        p.loadSampleForTests (tone, rate, "tone");
        CHECK (waitForBuilds (p, 1));
        setParameter (p, "shape", shape);
        setParameter (p, "fixedSeed", 1.0f);
        set (p);
        waitForBuilds (p, 1);
        Player x { p, {}, {} };
        x.run (static_cast<int> (1.5 * rate) / block, { { 0, on (57) } });
        return x.left;
    };
    const auto differs = [] (const std::vector<float>& a, const std::vector<float>& b) {
        double d = 0.0, e = 0.0;
        for (std::size_t i = 0; i < std::min (a.size(), b.size()); ++i)
        {
            d += (static_cast<double> (a[i]) - b[i]) * (static_cast<double> (a[i]) - b[i]);
            e += static_cast<double> (b[i]) * b[i];
        }
        return 10.0 * std::log10 ((d + 1e-30) / (e + 1e-30));
    };
    const auto all = [] (const char* what, float v) {
        return [what, v] (GssAudioProcessor& p) {
            for (int k = 1; k <= 8; ++k)
                setParameter (p, ("layer" + juce::String (k) + what).toRawUTF8(), v);
        };
    };
    for (const float shape : { 0.3f, 0.8f })
    {
        const auto dry = render (shape, [] (GssAudioProcessor&) {});
        // (2026-11-09: the amounts without their switches are leftovers: dry)
        const auto dryAgain = render (shape, [&] (GssAudioProcessor& p) {
            all ("Excite", 100.0f) (p);
            all ("Stretch", 100.0f) (p);
            all ("StripAmount", 100.0f) (p);
        });
        const auto excited = render (shape, [&] (GssAudioProcessor& p) {
            all ("ExciteOn", 1.0f) (p);
            all ("Excite", 100.0f) (p);
        });
        const auto inKey = render (shape, [&] (GssAudioProcessor& p) {
            all ("StretchOn", 1.0f) (p);
            all ("Stretch", 100.0f) (p);
        });
        const auto free = render (shape, [&] (GssAudioProcessor& p) {
            all ("StretchOn", 1.0f) (p);
            all ("Stretch", 100.0f) (p);
            all ("StretchMode", 1.0f) (p);
        });
        const auto skeleton = render (shape, [&] (GssAudioProcessor& p) {
            all ("StripOn", 1.0f) (p);
            all ("Strip", static_cast<float> (gss::Strip::skeleton)) (p);
            all ("StripAmount", 100.0f) (p);
        });
        std::printf ("  material through the plug-in (shape %.1f): off %s; against dry, excite %+.1f dB, stretch in key %+.1f, free %+.1f "
                     "(free against in key %+.1f), skeleton %+.1f\n",
                     static_cast<double> (shape), dryAgain == dry ? "as the default" : "CHANGED", differs (excited, dry), differs (inKey, dry),
                     differs (free, dry), differs (free, inKey), differs (skeleton, dry));
        CHECK (dryAgain == dry);
        // (2026-11-09) ALL LAYERS' masters: the effects off and the layers centred, any master the sound to the bit; layers far left
        // under Width 0: centred
        const auto mastered = render (shape, [&] (GssAudioProcessor& p) {
            for (const char* id : { "fxStretchMaster", "fxStripMaster", "fxExciteMaster", "fxDisperseMaster", "fxPrismMaster" })
                setParameter (p, id, 170.0f);
            setParameter (p, "spaceSpread", 160.0f);
            setParameter (p, "motionMaster", 30.0f);
            all ("Pan", -100.0f) (p);
            setParameter (p, "spaceWidth", 0.0f);
        });
        std::printf ("  ALL LAYERS' masters (the effects off, the layers centred by Width 0): %s\n", mastered == dry ? "the sound to the bit" : "CHANGED");
        CHECK (mastered == dry);
        CHECK (differs (excited, dry) > -30.0 && differs (inKey, dry) > -20.0 && differs (free, dry) > -20.0 && differs (free, inKey) > -20.0
               && differs (skeleton, dry) > -40.0);
    }
    // A project from before (no material controls): off; the summary.
    GssAudioProcessor p;
    prepare (p, rate);
    auto xml = p.getState().copyState().createXml();
    int removed = 0;
    if (xml != nullptr)
    {
        std::vector<juce::XmlElement*> material;
        for (auto* e : xml->getChildIterator())
        {
            const juce::String id = e->getStringAttribute ("id");
            if (id.endsWith ("Stretch") || id.endsWith ("StretchMode") || id.endsWith ("Strip") || id.endsWith ("StripAmount") || id.endsWith ("Excite")
                || id.endsWith ("StretchOn") || id.endsWith ("StripOn") || id.endsWith ("ExciteOn"))
                material.push_back (e);
        }
        for (auto* e : material)
            xml->removeChildElement (e, true);
        removed = static_cast<int> (material.size());
    }
    GssAudioProcessor q;
    prepare (q, rate);
    setParameter (q, "layer3Excite", 70.0f);
    setParameter (q, "layer3ExciteOn", 1.0f);
    if (xml != nullptr)
    {
        juce::MemoryBlock old;
        juce::AudioProcessor::copyXmlToBinary (*xml, old);
        q.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
    }
    const auto raw = [&q] (const char* id) { return q.getState().getRawParameterValue (id)->load(); };
    const bool off = raw ("layer3ExciteOn") == 0.0f && raw ("layer1StretchOn") == 0.0f && raw ("wholeStripOn") == 0.0f && raw ("layer8StretchMode") == 0.0f;
    std::printf ("  material: a project from before (%d controls taken out) loads with it %s\n", removed, off ? "off" : "NOT OFF");
    CHECK (removed == 136 && off);  // (17 clouds: the sixteen layers and the whole sound, 8 each)
    // A project from before the switches (2026-11-09): each effect on where its amount was not 0
    // (the old defaults: every amount 0, every strip off).
    {
        GssAudioProcessor o;
        prepare (o, rate);
        for (int k = 0; k <= 8; ++k)
        {
            const juce::String id = k < 8 ? "layer" + juce::String (k + 1) : juce::String ("whole");
            setParameter (o, (id + "Stretch").toRawUTF8(), 0.0f);
            setParameter (o, (id + "Excite").toRawUTF8(), 0.0f);
            setParameter (o, (id + "Strip").toRawUTF8(), 0.0f);
        }
        setParameter (o, "layer3Excite", 70.0f);
        setParameter (o, "layer5Strip", static_cast<float> (gss::Strip::shadow));
        setParameter (o, "wholeStretch", -30.0f);
        auto before = o.getState().copyState().createXml();
        std::vector<juce::XmlElement*> switches;
        for (auto* e : before->getChildIterator())
            if (const auto id = e->getStringAttribute ("id"); id.endsWith ("StretchOn") || id.endsWith ("StripOn") || id.endsWith ("ExciteOn"))
                switches.push_back (e);
        for (auto* e : switches)
            before->removeChildElement (e, true);
        GssAudioProcessor r;
        prepare (r, rate);
        juce::MemoryBlock old;
        juce::AudioProcessor::copyXmlToBinary (*before, old);
        r.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
        const auto rr = [&r] (const char* id) { return r.getState().getRawParameterValue (id)->load(); };
        const bool kept = rr ("layer3ExciteOn") == 1.0f && rr ("layer5StripOn") == 1.0f && rr ("wholeStretchOn") == 1.0f && rr ("layer2ExciteOn") == 0.0f
                       && rr ("layer1StretchOn") == 0.0f && rr ("layer1StripOn") == 0.0f && rr ("layer3Excite") == 70.0f;
        std::printf ("  material: a project from before the switches (%d taken out) keeps each effect as it was: %s\n", static_cast<int> (switches.size()),
                     kept ? "yes" : "NO");
        CHECK (switches.size() == 51 && kept);  // (17 clouds, 3 each)
    }
}

// Stage 5d (2026-11-08): the particle stage's controls change the sound (a prism's chord rebuilds the
// instrument with its copies' streams), off is the default exactly, and a project from before
// loads with it all off.
// The glitches through the plug-in (2026-11-09, Glitch.h): switched off with leftover chances (and
// the attacks' switch on) as the default; each on every layer changes the grains (shape 0.3), not the
// tiles (0.8); their masters at 0 % as off; the whole sound's in Classic; a project from before: off.
void testGlitchParams()
{
    const double rate = 48000.0;
    const int n = static_cast<int> (6.0 * rate);
    juce::AudioBuffer<float> tone (2, n);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / rate;
        double v = 0.0;
        for (int h = 1; h <= 6; ++h)
            v += 0.12 / h * std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * h * t);
        tone.setSample (0, i, static_cast<float> (v));
        tone.setSample (1, i, static_cast<float> (v));
    }
    const auto render = [&] (float shape, const std::function<void (GssAudioProcessor&)>& set, bool rebuilds = false) {
        GssAudioProcessor p;
        prepare (p, rate);
        p.setNonRealtime (true);  // (offline: every note in time, so equal settings sound equal whatever else the machine does)
        p.loadSampleForTests (tone, rate, "tone");
        CHECK (waitForBuilds (p, 1));
        setParameter (p, "shape", shape);
        setParameter (p, "fixedSeed", 1.0f);
        const int before = p.getStatus().builds;
        set (p);
        CHECK (waitForBuilds (p, rebuilds ? before + 1 : 1));  // (Classic: the instrument again)
        Player x { p, {}, {} };
        x.run (static_cast<int> (1.5 * rate) / block, { { 0, on (57) } });
        std::vector<float> both = x.left;
        both.insert (both.end(), x.right.begin(), x.right.end());
        return both;
    };
    const auto all = [] (const juce::String& what, float v) {
        return [what, v] (GssAudioProcessor& p) {
            for (int k = 1; k <= 8; ++k)
                setParameter (p, ("layer" + juce::String (k) + what).toRawUTF8(), v);
        };
    };
    const char* keys[] { "Ratchet", "Crush", "Zip", "Jump" };
    for (const float shape : { 0.3f, 0.8f })
    {
        const auto dry = render (shape, [] (GssAudioProcessor&) {});
        const auto leftovers = render (shape, [&] (GssAudioProcessor& p) {
            for (const char* key : keys)
                all (key, 90.0f) (p);  // (chances, no switch)
            setParameter (p, "glitchAttacks", 1.0f);
        });
        bool each = true, none = true;
        for (const char* key : keys)
        {
            const auto glitched = render (shape, [&] (GssAudioProcessor& p) { all (juce::String (key) + "On", 1.0f) (p); });
            const auto mastered = render (shape, [&] (GssAudioProcessor& p) {
                all (juce::String (key) + "On", 1.0f) (p);
                setParameter (p, ("fx" + juce::String (key) + "Master").toRawUTF8(), 0.0f);
            });
            each = each && glitched != dry;
            none = none && glitched == dry;
            CHECK (mastered == dry);
        }
        std::printf ("  glitches through the plug-in (shape %.1f): off with leftovers %s; each switched on %s; masters at 0 %% as off\n",
                     static_cast<double> (shape), leftovers == dry ? "as the default" : "CHANGED", each ? "changes the sound" : none ? "changes nothing" : "changes some");
        CHECK (leftovers == dry);
        CHECK (shape < 0.5f ? each : none);
    }
    // Classic: the whole sound's.
    const auto classicDry = render (0.3f, [] (GssAudioProcessor& p) { setParameter (p, "layerMode", 1.0f); }, true);
    const auto classicCrushed = render (0.3f, [] (GssAudioProcessor& p) {
        setParameter (p, "layerMode", 1.0f);
        setParameter (p, "wholeCrushOn", 1.0f);
    }, true);
    std::printf ("  glitches, Classic: the whole sound's crush %s\n", classicCrushed != classicDry ? "changes it" : "CHANGES NOTHING");
    CHECK (classicCrushed != classicDry);
    // A project from before (no glitch controls): off.
    GssAudioProcessor p;
    prepare (p, rate);
    auto xml = p.getState().copyState().createXml();
    int removed = 0;
    if (xml != nullptr)
    {
        std::vector<juce::XmlElement*> glitch;
        for (auto* e : xml->getChildIterator())
        {
            const juce::String id = e->getStringAttribute ("id");
            for (const char* key : keys)  // (exactly theirs: "beatJump" is the beat's jump, not a glitch)
            {
                const juce::String k (key);
                if ((id.startsWith ("layer") && (id.endsWith (k) || id.endsWith (k + "On"))) || id == "whole" + k || id == "whole" + k + "On"
                    || id == "fx" + k + "Master")
                    glitch.push_back (e);
            }
            if (id == "glitchAttacks")
                glitch.push_back (e);
        }
        for (auto* e : glitch)
            xml->removeChildElement (e, true);
        removed = static_cast<int> (glitch.size());
    }
    GssAudioProcessor q;
    prepare (q, rate);
    setParameter (q, "layer2ZipOn", 1.0f);
    setParameter (q, "wholeRatchetOn", 1.0f);
    setParameter (q, "glitchAttacks", 1.0f);
    if (xml != nullptr)
    {
        juce::MemoryBlock old;
        juce::AudioProcessor::copyXmlToBinary (*xml, old);
        q.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
    }
    const auto raw = [&q] (const char* id) { return q.getState().getRawParameterValue (id)->load(); };
    const bool off = raw ("layer2ZipOn") < 0.5f && raw ("wholeRatchetOn") < 0.5f && raw ("glitchAttacks") < 0.5f && raw ("layer2Zip") == 45.0f;
    std::printf ("  glitches: a project from before (%d controls removed) loads with them off %s\n", removed, off ? "yes" : "NO");
    // (2026-11-09) The well's mode: a new instance's the black hole; a project from before (no mode) the sink.
    {
        GssAudioProcessor fresh;
        prepare (fresh, rate);
        const float made = fresh.getState().getRawParameterValue ("wellMode")->load();
        auto state = fresh.getState().copyState().createXml();
        if (state != nullptr)
            if (auto* mode = state->getChildByAttribute ("id", "wellMode"))
                state->removeChildElement (mode, true);
        GssAudioProcessor older;
        prepare (older, rate);
        if (state != nullptr)
        {
            juce::MemoryBlock old;
            juce::AudioProcessor::copyXmlToBinary (*state, old);
            older.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
        }
        const float loaded = older.getState().getRawParameterValue ("wellMode")->load();
        std::printf ("  the well's mode: a new instance %.0f (black hole), a project from before %.0f (sink)\n", static_cast<double> (made), static_cast<double> (loaded));
        CHECK (made == 1.0f && loaded == 0.0f);
    }
    CHECK (removed == 4 * (2 * 17 + 1) + 1 && off);  // (17 clouds since 2026-11-10: sixteen layers and the whole sound)
}

void testParticleParams()
{
    const double rate = 48000.0;
    const int n = static_cast<int> (6.0 * rate);
    juce::AudioBuffer<float> tone (2, n);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / rate;
        double v = 0.0;
        for (int h = 1; h <= 6; ++h)
            v += 0.12 / h * std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * h * t);
        v += 0.05 * std::sin (2.0 * juce::MathConstants<double>::pi * 4400.0 * t);
        tone.setSample (0, i, static_cast<float> (v));
        tone.setSample (1, i, static_cast<float> (v));
    }
    int rebuilt = 0;
    const auto render = [&] (float shape, const std::function<void (GssAudioProcessor&)>& set, bool rebuilds = false) {
        GssAudioProcessor p;
        prepare (p, rate);
        p.setNonRealtime (true);  // (offline: every note in time, so equal settings sound equal whatever else the machine does)
        p.loadSampleForTests (tone, rate, "tone");
        CHECK (waitForBuilds (p, 1));
        setParameter (p, "shape", shape);
        setParameter (p, "fixedSeed", 1.0f);
        const int before = p.getStatus().builds;
        set (p);
        if (rebuilds && waitForBuilds (p, before + 1))
            ++rebuilt;
        waitForBuilds (p, 1);
        Player x { p, {}, {} };
        x.run (static_cast<int> (1.5 * rate) / block, { { 0, on (57) } });
        std::vector<float> both = x.left;
        both.insert (both.end(), x.right.begin(), x.right.end());
        return both;
    };
    const auto differs = [] (const std::vector<float>& a, const std::vector<float>& b) {
        double d = 0.0, e = 0.0;
        for (std::size_t i = 0; i < std::min (a.size(), b.size()); ++i)
        {
            d += (static_cast<double> (a[i]) - b[i]) * (static_cast<double> (a[i]) - b[i]);
            e += static_cast<double> (b[i]) * b[i];
        }
        return 10.0 * std::log10 ((d + 1e-30) / (e + 1e-30));
    };
    const auto all = [] (const char* what, float v) {
        return [what, v] (GssAudioProcessor& p) {
            for (int k = 1; k <= 8; ++k)
                setParameter (p, ("layer" + juce::String (k) + what).toRawUTF8(), v);
        };
    };
    for (const float shape : { 0.3f, 0.8f })
    {
        const auto dry = render (shape, [] (GssAudioProcessor&) {});
        const auto dryAgain = render (shape, [&] (GssAudioProcessor& p) {
            all ("PrismWidth", 80.0f) (p);  // (leftovers: no switch, no chord, no dispersion)
            all ("DisperseOrder", 2.0f) (p);
            all ("Disperse", 250.0f) (p);
        });
        const auto dispersed = render (shape, [&] (GssAudioProcessor& p) {
            all ("DisperseOn", 1.0f) (p);
            all ("Disperse", 250.0f) (p);
            all ("DisperseOrder", 1.0f) (p);
        });
        const auto prism = render (shape, [&] (GssAudioProcessor& p) {
            all ("PrismOn", 1.0f) (p);
            all ("Prism", static_cast<float> (gss::PrismChord::thirdFifth)) (p);
            all ("PrismAmount", 100.0f) (p);
        }, true);
        const auto orbit = render (shape, all ("Motion", static_cast<float> (gss::Motion::orbit)));
        const auto doppler = render (shape, [&] (GssAudioProcessor& p) {
            all ("Motion", static_cast<float> (gss::Motion::orbit)) (p);
            all ("Doppler", 1.0f) (p);
        });
        std::printf ("  particles through the plug-in (shape %.1f): off %s; against dry, disperse %+.1f dB, prism %+.1f; Doppler against the orbit "
                     "alone %+.1f\n",
                     static_cast<double> (shape), dryAgain == dry ? "as the default" : "CHANGED", differs (dispersed, dry), differs (prism, dry),
                     differs (doppler, orbit));
        CHECK (dryAgain == dry);
        CHECK (differs (dispersed, dry) > -20.0 && differs (prism, dry) > -20.0);
        if (shape < 0.6f)
            CHECK (differs (doppler, orbit) > -30.0);
        else
            CHECK (doppler == orbit);  // (the tiles: no Doppler)
    }
    std::printf ("  particles: the prism's chord rebuilt the instrument %d of 2 times\n", rebuilt);
    CHECK (rebuilt == 2);
    // A project from before (no particle controls): off.
    GssAudioProcessor p;
    prepare (p, rate);
    auto xml = p.getState().copyState().createXml();
    int removed = 0;
    if (xml != nullptr)
    {
        std::vector<juce::XmlElement*> particle;
        for (auto* e : xml->getChildIterator())
        {
            const juce::String id = e->getStringAttribute ("id");
            if (id.endsWith ("Disperse") || id.endsWith ("DisperseOrder") || id.endsWith ("Prism") || id.endsWith ("PrismWidth") || id.endsWith ("PrismAmount")
                || id.endsWith ("Doppler") || id.endsWith ("DisperseOn") || id.endsWith ("PrismOn"))
                particle.push_back (e);
        }
        for (auto* e : particle)
            xml->removeChildElement (e, true);
        removed = static_cast<int> (particle.size());
    }
    GssAudioProcessor q;
    prepare (q, rate);
    setParameter (q, "layer3Disperse", 120.0f);
    setParameter (q, "layer3DisperseOn", 1.0f);
    setParameter (q, "layer2Prism", 3.0f);
    setParameter (q, "layer2PrismOn", 1.0f);
    setParameter (q, "wholeDoppler", 1.0f);
    if (xml != nullptr)
    {
        juce::MemoryBlock old;
        juce::AudioProcessor::copyXmlToBinary (*xml, old);
        q.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
    }
    const auto raw = [&q] (const char* id) { return q.getState().getRawParameterValue (id)->load(); };
    const bool off = raw ("layer3DisperseOn") == 0.0f && raw ("layer2PrismOn") == 0.0f && raw ("wholeDoppler") == 0.0f && raw ("layer5PrismAmount") == 50.0f;
    std::printf ("  particles: a project from before (%d controls taken out) loads with them %s\n", removed, off ? "off" : "NOT OFF");
    CHECK (removed == 136 && off);  // (17 clouds: the sixteen layers and the whole sound, 8 each)
    // (stage 5e) The gravity well: changes the sound; a project from before loads without it.
    const auto dry = render (0.3f, [] (GssAudioProcessor&) {});
    const auto pulled = render (0.3f, [] (GssAudioProcessor& r) {
        setParameter (r, "wellOn", 1.0f);
        setParameter (r, "wellAmount", 100.0f);
        setParameter (r, "wellX", 0.0f);
        setParameter (r, "wellDistance", 0.0f);
    });
    GssAudioProcessor w;
    prepare (w, rate);
    auto wellXml = w.getState().copyState().createXml();
    int wellRemoved = 0;
    if (wellXml != nullptr)
    {
        std::vector<juce::XmlElement*> wells;
        for (auto* e : wellXml->getChildIterator())
            if (e->getStringAttribute ("id").startsWith ("well"))
                wells.push_back (e);
        for (auto* e : wells)
            wellXml->removeChildElement (e, true);
        wellRemoved = static_cast<int> (wells.size());
    }
    GssAudioProcessor v;
    prepare (v, rate);
    setParameter (v, "wellAmount", 60.0f);
    setParameter (v, "wellOn", 1.0f);
    if (wellXml != nullptr)
    {
        juce::MemoryBlock old;
        juce::AudioProcessor::copyXmlToBinary (*wellXml, old);
        v.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
    }
    const bool wellOff = v.getState().getRawParameterValue ("wellOn")->load() == 0.0f;
    std::printf ("  objects: the gravity well against dry %+.1f dB; a project from before (%d controls taken out) loads %s\n", differs (pulled, dry),
                 wellRemoved, wellOff ? "without it" : "WITH IT");
    CHECK (differs (pulled, dry) > -20.0 && wellRemoved == 6 && wellOff);
    // (stage 5e) The fog: the layers far back, fog on, changes the sound.
    const auto far = render (0.3f, [] (GssAudioProcessor& r) {
        for (int k = 1; k <= 8; ++k)
            setParameter (r, ("layer" + juce::String (k) + "Distance").toRawUTF8(), 100.0f);
    });
    const auto foggy = render (0.3f, [] (GssAudioProcessor& r) {
        for (int k = 1; k <= 8; ++k)
            setParameter (r, ("layer" + juce::String (k) + "Distance").toRawUTF8(), 100.0f);
        setParameter (r, "fogOn", 1.0f);
        setParameter (r, "fogAmount", 100.0f);
    });
    std::printf ("  objects: the fog against the layers far back without it %+.1f dB\n", differs (foggy, far));
    CHECK (differs (foggy, far) > -20.0);
    // (stage 5e) The strings and a pane of glass where the layers are.
    const auto strung = render (0.3f, [] (GssAudioProcessor& r) {
        for (int k = 1; k <= 8; ++k)
            setParameter (r, ("layer" + juce::String (k) + "Distance").toRawUTF8(), 70.0f);
        setParameter (r, "stringsOn", 1.0f);
        setParameter (r, "stringsAmount", 100.0f);
    });
    const auto atStrings = render (0.3f, [] (GssAudioProcessor& r) {
        for (int k = 1; k <= 8; ++k)
            setParameter (r, ("layer" + juce::String (k) + "Distance").toRawUTF8(), 70.0f);
    });
    const auto glazed = render (0.3f, [] (GssAudioProcessor& r) {
        setParameter (r, "glass2On", 1.0f);
        setParameter (r, "glass2Amount", 90.0f);
        setParameter (r, "glass2Distance", 0.0f);
        setParameter (r, "glass2Size", 60.0f);
    });
    std::printf ("  objects: the strings against the layers at their depth without them %+.1f dB; a pane where the layers are against dry %+.1f dB\n",
                 differs (strung, atStrings), differs (glazed, dry));
    CHECK (differs (strung, atStrings) > -30.0 && differs (glazed, dry) > -20.0);
}

void testMotionParams()
{
    const double rate = 48000.0;
    const int n = static_cast<int> (6.0 * rate);
    juce::AudioBuffer<float> mono (2, n);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / rate;
        const auto v = static_cast<float> (0.2 * std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * t)
                                           + 0.1 * std::sin (2.0 * juce::MathConstants<double>::pi * 1760.0 * t));
        mono.setSample (0, i, v);
        mono.setSample (1, i, v);
    }
    const auto measure = [&] (int kind, float amount, float shape, double& lo, double& hi, double& level) {
        GssAudioProcessor p;
        prepare (p, rate);
        p.loadSampleForTests (mono, rate, "mono");
        CHECK (waitForBuilds (p, 1));
        setParameter (p, "shape", shape);
        setParameter (p, "fixedSeed", 1.0f);
        for (int k = 0; k < 8; ++k)
        {
            const juce::String id = "layer" + juce::String (k + 1);
            setParameter (p, (id + "Motion").toRawUTF8(), static_cast<float> (kind));
            setParameter (p, (id + "MotionAmount").toRawUTF8(), amount);
        }
        waitForBuilds (p, 1);
        Player x { p, {}, {} };
        x.run (static_cast<int> (5.0 * rate) / block, { { 0, on (57) } });
        lo = 100.0;
        hi = -100.0;
        const auto win = static_cast<std::size_t> (rate / 4);
        double sum = 0.0;
        for (std::size_t a = static_cast<std::size_t> (rate / 2); a + win <= x.left.size(); a += win)
        {
            double l = 0.0, r = 0.0;
            for (std::size_t i = a; i < a + win; ++i)
            {
                l += static_cast<double> (x.left[i]) * x.left[i];
                r += static_cast<double> (x.right[i]) * x.right[i];
            }
            const double d = 10.0 * std::log10 ((l + 1e-20) / (r + 1e-20));
            lo = std::min (lo, d);
            hi = std::max (hi, d);
            sum += l + r;
        }
        level = 10.0 * std::log10 (sum + 1e-20);
    };
    for (const float shape : { 0.3f, 0.8f })
    {
        double lo0 = 0.0, hi0 = 0.0, level0 = 0.0;
        measure (0, 50.0f, shape, lo0, hi0, level0);
        std::printf ("  motion params, shape %.1f: none  L-R %+.1f .. %+.1f dB\n", shape, lo0, hi0);
        for (int kind = 1; kind <= 9; ++kind)
            for (const float amount : { 50.0f, 100.0f })
            {
                double lo = 0.0, hi = 0.0, level = 0.0;
                measure (kind, amount, shape, lo, hi, level);
                std::printf ("    %-9s %3.0f %%: L-R %+.1f .. %+.1f dB, level %+.1f dB\n", GssAudioProcessor::motionNames()[kind].toRawUTF8(), amount, lo, hi,
                             level - level0);
            }
    }
}

// A note's left channel, offline (the same every time for the same slot).
std::vector<float> offlineNote (GssAudioProcessor& p, double rate)
{
    p.reset();
    Player x { p, {}, {} };
    const int second = static_cast<int> (rate) / block;
    x.run (second, { { 0, on (69) } });
    x.run (second / 2, { { 0, off (69) } });
    return x.left;
}

double rms (const std::vector<float>& x)
{
    double sum = 0.0;
    for (float v : x)
        sum += static_cast<double> (v) * v;
    return 10.0 * std::log10 (sum / std::max<std::size_t> (1, x.size()) + 1e-30);
}

// Saving (S3-3): the sample goes into the project (lossless): restored with its file gone, it
// plays as before (the same analysis, from the analysis cache even: the same render); with
// "save the sample" off only its path goes in (the file gone: said so); a state from before
// S3-3 (JUCE's binary XML alone) still loads its parameters and file.
void testProjectSample()
{
    const double rate = 48000.0;
    const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_embedded.wav");
    {
        const auto audio = testSample (rate);
        file.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (new juce::FileOutputStream (file), rate, 2, 24, {}, 0));
        CHECK (writer != nullptr && writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples()));
    }
    juce::MemoryBlock embedded, pathOnly;
    std::vector<float> first;
    {
        GssAudioProcessor p;
        p.setNonRealtime (true);
        prepare (p, rate);
        setParameter (p, "keyRoot", 9.0f);
        setParameter (p, "shape", 0.4f);
        p.loadSample (file);
        CHECK (waitForBuilds (p, 1));
        first = offlineNote (p, rate);
        p.getStateInformation (embedded);
        p.setEmbedSample (false);
        p.getStateInformation (pathOnly);
    }
    file.deleteFile();
    GssAudioProcessor restored;
    restored.setNonRealtime (true);
    prepare (restored, rate);
    restored.setStateInformation (embedded.getData(), static_cast<int> (embedded.getSize()));
    CHECK (waitForBuilds (restored, 1));
    const auto again = offlineNote (restored, rate);
    const auto status = restored.getStatus().text;
    std::printf ("  project with the sample: %.2f MB (path only %.3f MB); the file deleted, restored: %s; renders %s\n", embedded.getSize() / 1e6,
                 pathOnly.getSize() / 1e6, status.toRawUTF8(), again == first ? "the same" : "DIFFERENT");
    CHECK (status.startsWith ("Ready: gss_embedded.wav") && status.contains ("from the analysis cache") && again == first
           && embedded.getSize() > 10 * pathOnly.getSize());
    CHECK (restored.getEmbedSample());
    // Saved again, it is the same sample: restoring it changes nothing (no new analysis).
    juce::MemoryBlock resaved;
    restored.getStateInformation (resaved);
    const int builds = restored.getStatus().builds;
    restored.setStateInformation (resaved.getData(), static_cast<int> (resaved.getSize()));
    std::this_thread::sleep_for (std::chrono::milliseconds (300));
    CHECK (restored.getStatus().builds == builds);
    // Path only, the file gone.
    GssAudioProcessor missing;
    prepare (missing, rate);
    missing.setStateInformation (pathOnly.getData(), static_cast<int> (pathOnly.getSize()));
    CHECK (waitForBuilds (missing, 1));
    CHECK (missing.getStatus().text.contains ("the file is missing") && ! missing.getEmbedSample());
    // A state from before: JUCE's binary XML, the parameters and the path.
    {
        auto tree = juce::ValueTree ("GSS");
        juce::ValueTree param ("PARAM");
        param.setProperty ("id", "shape", nullptr);
        param.setProperty ("value", 0.8, nullptr);
        tree.appendChild (param, nullptr);
        tree.setProperty ("samplePath", "", nullptr);
        juce::MemoryBlock old;
        juce::AudioProcessor::copyXmlToBinary (*tree.createXml(), old);
        GssAudioProcessor legacy;
        legacy.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
        auto* shape = legacy.getState().getParameter ("shape");
        CHECK (std::abs (shape->convertFrom0to1 (shape->getValue()) - 0.8f) < 1e-3f);
    }
}

// The analysis cache (S3-3): a sample analysed once is loaded from the cache the next time (the
// same render; faster); a damaged cache file is analysed again (and replaced); another key is
// another entry; the size limit keeps the folder under it (the newest kept); clearing empties it.
void testAnalysisCachePlugin()
{
    const double rate = 48000.0;
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_cache_test");
    folder.deleteRecursively();
    const auto run = [&] (float keyRoot, juce::int64 limit, std::vector<float>* note) {
        GssAudioProcessor p;
        p.setNonRealtime (true);
        p.setAnalysisCache (std::make_unique<AnalysisCache> (folder, limit));
        prepare (p, rate);
        setParameter (p, "keyRoot", keyRoot);
        p.loadSampleForTests (testSample (rate), rate, "cached tones");
        waitForBuilds (p, 1);
        if (note != nullptr)
            *note = offlineNote (p, rate);
        return p.getStatus().text;
    };
    std::vector<float> analysed, cached;
    const auto firstText = run (9.0f, AnalysisCache::defaultLimitBytes, &analysed);
    const auto files = folder.findChildFiles (juce::File::findFiles, false, "*.gssa");
    const auto secondText = run (9.0f, AnalysisCache::defaultLimitBytes, &cached);
    std::printf ("  analysis cache: first '%s'\n                  then   '%s'; renders %s\n", firstText.toRawUTF8(), secondText.toRawUTF8(),
                 cached == analysed ? "the same" : "DIFFERENT");
    CHECK (firstText.contains ("analysed in") && secondText.contains ("from the analysis cache") && cached == analysed && files.size() == 1);
    // Damaged: analysed again, the file replaced.
    if (files.size() == 1)
    {
        juce::MemoryBlock bytes;
        files[0].loadFileAsData (bytes);
        static_cast<char*> (bytes.getData())[bytes.getSize() / 2] ^= 0x5a;
        bytes.setSize (bytes.getSize() - 100);
        files[0].replaceWithData (bytes.getData(), bytes.getSize());
    }
    const auto damagedText = run (9.0f, AnalysisCache::defaultLimitBytes, nullptr);
    const auto afterDamage = run (9.0f, AnalysisCache::defaultLimitBytes, nullptr);
    CHECK (damagedText.contains ("analysed in") && afterDamage.contains ("from the analysis cache"));
    // Another key: another entry; a limit of one entry's size keeps only the newest.
    run (2.0f, AnalysisCache::defaultLimitBytes, nullptr);
    const auto two = folder.findChildFiles (juce::File::findFiles, false, "*.gssa").size();
    const auto entry = files.isEmpty() ? juce::int64 { 0 } : files[0].getSize();
    run (4.0f, entry + entry / 2, nullptr);
    const auto kept = folder.findChildFiles (juce::File::findFiles, false, "*.gssa");
    std::printf ("  analysis cache: two keys %d entries; with room for one, %d kept\n", static_cast<int> (two), static_cast<int> (kept.size()));
    CHECK (two == 2 && kept.size() == 1);
    AnalysisCache (folder).clear();
    CHECK (folder.findChildFiles (juce::File::findFiles, false, "*.gssa").isEmpty());
    folder.deleteRecursively();
}

// Presets (S3-3): saved without the sample, then the settings changed: loading it brings the
// settings back and keeps the sample; saved with the sample, a fresh instance gets both; a file
// that is no preset is refused, said so.
void testPresets()
{
    const double rate = 48000.0;
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_presets_test");
    folder.deleteRecursively();
    const auto plain = folder.getChildFile ("plain.gsspreset"), full = folder.getChildFile ("full.gsspreset");
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    setParameter (p, "keyRoot", 9.0f);
    juce::String error;
    CHECK (! p.savePreset (full, true, error) && error.contains ("no sample"));  // nothing loaded yet
    p.loadSampleForTests (testSample (rate), rate, "preset tones");
    CHECK (waitForBuilds (p, 1));
    setParameter (p, "shape", 0.65f);
    setParameter (p, "layerRandomOffset", 0.25f);
    CHECK (p.savePreset (plain, false, error) && p.savePreset (full, true, error));
    const auto value = [] (GssAudioProcessor& x, const char* id) {
        auto* parameter = x.getState().getParameter (id);
        return parameter->convertFrom0to1 (parameter->getValue());
    };
    setParameter (p, "shape", 0.1f);
    setParameter (p, "layerRandomOffset", 0.0f);
    const int builds = p.getStatus().builds;
    CHECK (p.loadPreset (plain, error));
    std::this_thread::sleep_for (std::chrono::milliseconds (300));
    CHECK (std::abs (value (p, "shape") - 0.65f) < 1e-3f && std::abs (value (p, "layerRandomOffset") - 0.25f) < 1e-3f
           && p.getStatus().builds == builds && p.getStatus().text.contains ("preset tones"));
    GssAudioProcessor fresh;
    fresh.setNonRealtime (true);
    prepare (fresh, rate);
    CHECK (fresh.loadPreset (full, error));
    CHECK (waitForBuilds (fresh, 1));
    std::printf ("  presets: %.3f MB without the sample, %.2f MB with; a fresh instance: '%s'\n", plain.getSize() / 1e6, full.getSize() / 1e6,
                 fresh.getStatus().text.toRawUTF8());
    CHECK (fresh.getStatus().text.startsWith ("Ready: preset tones") && std::abs (value (fresh, "shape") - 0.65f) < 1e-3f
           && std::abs (value (fresh, "keyRoot") - 9.0f) < 1e-3f);
    const auto junk = folder.getChildFile ("junk.gsspreset");
    junk.replaceWithText ("not a preset");
    CHECK (! fresh.loadPreset (junk, error) && error.isNotEmpty());
    folder.deleteRecursively();
}

// The editor: the sample's overview (its waveform and each layer's level) once analysed, the
// playing note's playheads, audio files taken by drag and drop (others not), a dropped file
// loaded; drawn at 125 % into an image (written next to the test for a look).
void testEditor()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    setParameter (p, "keyRoot", 9.0f);
    setParameter (p, "layer2Offset", 0.6f);
    setParameter (p, "layer4Speed", 2.0f);
    setParameter (p, "layer6Spray", 3.0f);
    setParameter (p, "layer5Mute", 1.0f);
    p.loadSampleForTests (testSample (rate), rate, "test tones");
    CHECK (waitForBuilds (p, 1));
    const auto overview = p.getOverview();
    CHECK (overview != nullptr && overview->layers == 6 && std::abs (overview->seconds - 4.0) < 0.01
           && overview->waveMax.size() == static_cast<std::size_t> (GssAudioProcessor::Overview::columns)
           && overview->layerLevel.size() == 6u * GssAudioProcessor::Overview::columns
           && overview->layerSpectrum.size() == 6u * GssAudioProcessor::Overview::spectrumRows * GssAudioProcessor::Overview::columns);
    float loudest = 0.0f, widest = 0.0f;
    for (float v : overview->layerLevel)
        loudest = std::max (loudest, v);
    for (std::size_t c = 0; c < overview->waveMax.size(); ++c)
        widest = std::max (widest, overview->waveMax[c] - overview->waveMin[c]);
    CHECK (loudest == 1.0f && widest > 0.3f);
    CHECK (p.getPlayheads().layers == 0);  // no note yet
    Player play { p, {}, {} };
    const int second = static_cast<int> (rate) / block;
    play.run (second, { { 0, on (69) } });  // held: one second in
    const auto heads = p.getPlayheads();
    std::printf ("  editor: playheads one second into a note: main %.2f s, layer 2 %.2f s (0.6 s later: reads earlier), layer 4 %.2f s (2x)\n",
                 heads.main, heads.at[1], heads.at[3]);
    CHECK (heads.layers == 6 && std::abs (heads.main - 1.0) < 0.05 && std::abs (heads.at[1] - (heads.main - 0.6)) < 1e-6
           && std::abs (heads.at[3] - 2.0 * heads.main) < 1e-6 && heads.gain[4] == 0.0f
           && std::abs (heads.spray[5] - 0.4) < 1e-6);  // 3 x 0.15 s, held to the largest spray

    std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
    auto* editor = dynamic_cast<GssAudioProcessorEditor*> (base.get());
    CHECK (editor != nullptr);
    if (editor == nullptr)
        return;
    editor->refreshNow();
    // The note's grains, tiles and attacks reach the view as they start (the last blocks' still showing).
    play.run (4);
    editor->refreshNow();
    std::printf ("  editor: %d particles shown a few blocks on\n", editor->sampleView().particlesShown());
    CHECK (editor->sampleView().particlesShown() > 0);
    CHECK (GssAudioProcessorEditor::isAudioFile ("C:/a/b.WAV") && GssAudioProcessorEditor::isAudioFile ("x.flac")
           && ! GssAudioProcessorEditor::isAudioFile ("x.txt") && ! GssAudioProcessorEditor::isAudioFile ("wav"));
    CHECK (editor->isInterestedInFileDrag ({ "a.txt", "b.aiff" }) && ! editor->isInterestedInFileDrag ({ "a.txt", "b.mid" }));
    editor->setSize (GssAudioProcessorEditor::baseWidth * 5 / 4, GssAudioProcessorEditor::baseHeight * 5 / 4);
    play.run (4);
    editor->refreshNow();
    std::this_thread::sleep_for (std::chrono::milliseconds (40));  // the particles in the picture a little way into their lives
    editor->refreshNow();
    const juce::Image image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
    const auto snapshot = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("editor_snapshot.png");
    snapshot.deleteFile();
    {
        juce::FileOutputStream out (snapshot);
        juce::PNGImageFormat png;
        CHECK (out.openedOk() && png.writeImageToStream (image, out));
    }
    std::printf ("  editor: %d x %d at 125 %%, snapshot %s\n", image.getWidth(), image.getHeight(), snapshot.getFullPathName().toRawUTF8());
    CHECK (image.getWidth() == GssAudioProcessorEditor::baseWidth * 5 / 4);

    // Stage 4: a press on window A a quarter across: Position 25 % (the user's change), the key's
    // tonic sounding there; the release stops it. (B, empty: a strip.)
    {
        play.run (second, { { 0, off (69) } });
        play.run (2 * second);
        Player press { p, {}, {} };
        editor->pressWindow (GssAudioProcessor::slotA, 0.25f);
        press.run (second / 2);
        const float position = p.getState().getRawParameterValue ("position")->load();
        editor->releaseWindow();
        press.run (3 * second);
        const double held = press.rmsDb (static_cast<std::size_t> (0.1 * rate), static_cast<std::size_t> (0.45 * rate)),
                     after = press.rmsDb (static_cast<std::size_t> (2.0 * rate), static_cast<std::size_t> (3.4 * rate));
        std::printf ("  editor: window A pressed at 25 %%: Position %.2f %%, %.1f dB while held, %.1f dB after the release; B (empty, open) %d px high\n",
                     static_cast<double> (position), held, after, editor->sampleViewOf (GssAudioProcessor::slotB).getHeight());
        CHECK (std::abs (position - 25.0f) < 0.01f && held > -40.0 && after < -90.0 && ! editor->sampleViewOf (GssAudioProcessor::slotB).thin());
        setParameter (p, "position", 0.0f);
    }
    // (2026-11-25) A macro on Position (from 20 % to 80 %): a press at 50 % turns it to half way,
    // one at 10 % as low as it goes (Position 20 %).
    {
        auto* pos = p.getState().getParameter ("position");
        const auto heldMacro = p.macroHolding ("position");
        CHECK (p.linkMacro (5, "position", pos->convertTo0to1 (20.0f), pos->convertTo0to1 (80.0f)));
        editor->pressWindow (GssAudioProcessor::slotA, 0.5f);
        const float macroAt = p.getState().getRawParameterValue ("macro6")->load(), heardAt = p.valueHeard ("position");
        editor->releaseWindow();
        editor->pressWindow (GssAudioProcessor::slotA, 0.1f);
        const float lowMacro = p.getState().getRawParameterValue ("macro6")->load(), lowHeard = p.valueHeard ("position");
        editor->releaseWindow();
        std::printf ("  a press with macro 6 on Position (20..80 %%): at 50 %% the macro %.1f %%, Position %.1f %%; at 10 %% %.1f %%, %.1f %% (it held before: %d)\n",
                     macroAt, heardAt, lowMacro, lowHeard, heldMacro);
        CHECK (std::abs (macroAt - 50.0f) < 0.5f && std::abs (heardAt - 50.0f) < 0.5f && lowMacro < 0.5f && std::abs (lowHeard - 20.0f) < 0.5f);
        p.unlinkMacro ("position");
        setParameter (p, "position", 0.0f);
    }

    // A dropped audio file is loaded (a text file is not).
    const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_dropped.wav");
    {
        const auto audio = testSample (rate);
        file.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (new juce::FileOutputStream (file), rate, 2, 24, {}, 0));
        CHECK (writer != nullptr && writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples()));
    }
    editor->filesDropped ({ "C:/nowhere/notes.txt" }, 10, 10);
    CHECK (p.getSampleFile() == juce::File());
    editor->filesDropped ({ "C:/nowhere/notes.txt", file.getFullPathName() }, 10, 10);
    CHECK (p.getSampleFile() == file);
    CHECK (waitForBuilds (p, 2) && p.getStatus().text.startsWith ("Ready: gss_dropped.wav"));

    // Its size (as a scale) is saved with the project and comes back.
    juce::MemoryBlock saved;
    p.getStateInformation (saved);
    base = nullptr;
    GssAudioProcessor restored;
    restored.setStateInformation (saved.getData(), static_cast<int> (saved.getSize()));
    CHECK (std::abs (restored.getEditorScale() - 1.25f) < 1e-3f);
    // Reopened at that scale. (On a screen that does not hold it: as large as the screen holds,
    // testEditorFitsScreen; the tests' editors leave the screen out, so this is the scale itself.)
    std::unique_ptr<juce::AudioProcessorEditor> again (restored.createEditor());
    std::printf ("  editor: saved at 125 %%, reopened at %d x %d\n", again->getWidth(), again->getHeight());
    CHECK (again->getWidth() == juce::roundToInt (GssAudioProcessorEditor::baseWidth * 1.25f) && again->getHeight() == juce::roundToInt (GssAudioProcessorEditor::baseHeight * 1.25f));
    again = nullptr;
    file.deleteFile();
}

// A / B in the plug-in (S3-4): B loaded beside A (A's analysis kept), at mix 0 the very same as A
// alone, all B playing B's (brought to A's loudness, or not), each layer's A/B; saved with the
// project and in presets with both samples (a preset with A's alone takes B out); B's sample key
// analyses B again (A kept); B out again; the editor's B view (B's grains only).
juce::AudioBuffer<float> sineSample (double rate, double seconds, double hz, float level)
{
    juce::AudioBuffer<float> audio (2, static_cast<int> (seconds * rate));
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        const auto v = static_cast<float> (level * std::sin (2.0 * juce::MathConstants<double>::pi * hz * i / rate));
        audio.setSample (0, i, v);
        audio.setSample (1, i, v);
    }
    return audio;
}

// The power (dB) within +-8 % of hz in the left channel over [from, to) (Hann, one FFT): a
// tone's whole lobe, as grains of random phase spread it.
double bandDb (const std::vector<float>& x, std::size_t from, std::size_t to, double rate, double hz)
{
    const int order = 16, n = 1 << order;
    to = std::min ({ to, x.size(), from + static_cast<std::size_t> (n) });
    juce::dsp::FFT fft (order);
    std::vector<float> data (static_cast<std::size_t> (2 * n), 0.0f);
    for (std::size_t i = from; i < to; ++i)
        data[i - from] = x[i] * static_cast<float> (0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * static_cast<double> (i - from) / static_cast<double> (to - from)));
    fft.performRealOnlyForwardTransform (data.data(), true);
    double sum = 0.0;
    for (int b = static_cast<int> (std::ceil (hz * 0.92 * n / rate)); b <= static_cast<int> (hz * 1.08 * n / rate); ++b)
    {
        const double re = data[static_cast<std::size_t> (2 * b)], im = data[static_cast<std::size_t> (2 * b + 1)];
        sum += re * re + im * im;
    }
    const double len = static_cast<double> (std::max<std::size_t> (1, to - from));
    return 10.0 * std::log10 (sum / (len * len) + 1e-30);
}

// Every parameter with a step lands on its grid: where nothing is asked for the value is 0, not
// a hair beside it. (A compiler that fuses a multiply and an add into one rounding makes JUCE's
// snapping of a range from -100 in steps of 0.1 answer 0.0000015 for 0. "Is there any of it?" then
// answers yes everywhere: B's share of a layer starts B's streams at a mix of 0, a pan of 0 is
// not the centre, a stretch of 0 turns its switch on in an old project. The build asks such
// compilers not to fuse: CMakeLists.txt, -ffp-contract=off; test_contract.bat is this failing.)
void testParametersOnTheirGrid()
{
    GssAudioProcessor p;
    int checked = 0, offAtStart = 0, offWhenSet = 0;
    juce::String firstOff;
    for (auto* each : p.getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (each))
        {
            const auto& range = ranged->getNormalisableRange();
            const auto* raw = p.getState().getRawParameterValue (ranged->getParameterID());
            if (raw == nullptr || range.interval <= 0.0f || range.start > 0.0f || range.end < 0.0f)
                continue;
            ++checked;
            // (a hair: far less than a step; a small default that is meant, or a grid with no 0 on it, is not one)
            const auto hair = [&range] (float v) { return v != 0.0f && std::abs (v) < 0.01f * range.interval; };
            // as the plug-in starts: a default of nothing is nothing
            const float atStart = raw->load();
            const bool startOff = hair (atStart);
            // set to nothing by the host or by a control
            const float before = ranged->getValue();
            ranged->setValueNotifyingHost (ranged->convertTo0to1 (0.0f));
            const float whenSet = raw->load();
            ranged->setValueNotifyingHost (before);
            offAtStart += startOff ? 1 : 0;
            offWhenSet += hair (whenSet) ? 1 : 0;
            if ((startOff || hair (whenSet)) && firstOff.isEmpty())
                firstOff = ranged->getParameterID() + " (" + juce::String (static_cast<double> (startOff ? atStart : whenSet), 10) + ")";
        }
    std::printf ("  parameters on their grid: %d with a step and 0 in reach; beside 0 at the start %d, when set to 0 %d%s%s\n", checked, offAtStart,
                 offWhenSet, firstOff.isEmpty() ? "" : ", the first ", firstOff.toRawUTF8());
    CHECK (checked > 100 && offAtStart == 0 && offWhenSet == 0);
}

void testABPlugin()
{
    const double rate = 48000.0, aHz = 300.0, bHz = 1200.0;
    const auto setUp = [&] (GssAudioProcessor& p) {
        p.setNonRealtime (true);
        prepare (p, rate);
        setParameter (p, "snap", 0.0f);   // the tones where they are
        setParameter (p, "align", 2.0f);  // (no shift for a detected key)
        setParameter (p, "alignB", 2.0f);
        setParameter (p, "shape", 1.0f);  // tiles: a tone's level exact (grains of random phase make it swing a dB or two)
    };
    const auto toneA = sineSample (rate, 4.0, aHz, 0.3f), toneB = sineSample (rate, 6.0, bHz, 0.15f);  // B: 6 dB lower, longer
    // A note held a second, then let go and silence (the next note starts from nothing).
    const auto note = [&] (GssAudioProcessor& p) {
        Player play { p, {}, {} };
        const int second = static_cast<int> (rate) / block;
        play.run (second + second / 2, { { 0, on (60) }, { second + 1, off (60) } });
        return play;
    };
    const auto levels = [&] (const Player& play, double& a, double& b) {
        const auto from = static_cast<std::size_t> (0.3 * rate), to = static_cast<std::size_t> (1.0 * rate);
        a = bandDb (play.left, from, to, rate, aHz);
        b = bandDb (play.left, from, to, rate, bHz);
    };

    GssAudioProcessor alone, p;
    setUp (alone);
    setUp (p);
    alone.loadSampleForTests (toneA, rate, "tone A");
    p.loadSampleForTests (toneA, rate, "tone A");
    CHECK (waitForBuilds (alone, 1) && waitForBuilds (p, 1));
    const juce::String aText = p.getStatus().text;
    p.loadSampleForTests (toneB, rate, "tone B", GssAudioProcessor::slotB);
    CHECK (waitForBuilds (p, 2));
    const auto loaded = p.getStatus();
    const auto overviewB = p.getOverview (GssAudioProcessor::slotB);
    std::printf ("  plug-in A/B: B loaded: '%s' (A '%s')\n", loaded.textB.toRawUTF8(), loaded.text.toRawUTF8());
    CHECK (loaded.text == aText && loaded.textB.startsWith ("Ready: tone B") && p.hasSample (GssAudioProcessor::slotB)
           && overviewB != nullptr && std::abs (overviewB->seconds - 6.0) < 0.01 && p.getOverview()->seconds < 4.01);

    // Mix 0: as A alone, sample for sample.
    const Player reference = note (alone), mixed0 = note (p);
    {
        // (how far apart, if they are: the first sample, how many, the largest)
        std::size_t differing = 0, first = 0;
        float largest = 0.0f;
        for (std::size_t i = 0; i < std::min (reference.left.size(), mixed0.left.size()); ++i)
            if (const float d = std::abs (reference.left[i] - mixed0.left[i]); d > 0.0f)
            {
                first = differing == 0 ? i : first;
                ++differing;
                largest = std::max (largest, d);
            }
        std::printf ("  plug-in A/B: mix 0 against A alone: %d of %d samples differ (the first at %d, the largest by %.3g)\n", static_cast<int> (differing),
                     static_cast<int> (reference.left.size()), static_cast<int> (first), static_cast<double> (largest));
    }
    CHECK (reference.left == mixed0.left && reference.right == mixed0.right);
    double a0 = 0.0, b0 = 0.0, a1 = 0.0, b1 = 0.0, aRaw = 0.0, bRaw = 0.0, aLayers = 0.0, bLayers = 0.0;
    levels (mixed0, a0, b0);
    setParameter (p, "mixB", 100.0f);
    levels (note (p), a1, b1);
    setParameter (p, "matchLevels", 0.0f);
    levels (note (p), aRaw, bRaw);
    setParameter (p, "matchLevels", 1.0f);
    setParameter (p, "mixB", 0.0f);
    for (int k = 1; k <= GssAudioProcessor::layerControls; ++k)
        setParameter (p, ("layer" + juce::String (k) + "MixB").toRawUTF8(), 100.0f);
    levels (note (p), aLayers, bLayers);
    for (int k = 1; k <= GssAudioProcessor::layerControls; ++k)
        setParameter (p, ("layer" + juce::String (k) + "MixB").toRawUTF8(), 0.0f);
    std::printf ("  plug-in A/B: mix 0: A %.1f dB, B %.1f; all B: A %.1f, B %.1f (unmatched %.1f); the layers all B: A %.1f, B %.1f\n", a0, b0,
                 a1, b1, bRaw, aLayers, bLayers);
    // (B matched to A within 1.5 dB: 1.2 dB here. Before 2026-11-06 the gap read 0.9 dB: JUCE's
    // limiter, then on the output, pressed everything over -10 dBFS 4:1 and added 3.75 dB, which
    // narrowed it; the look-ahead limiter leaves the sound under its ceiling alone.)
    CHECK (a0 > b0 + 40.0 && b1 > a1 + 40.0 && std::abs (b1 - a0) < 1.5 && std::abs (bRaw - (a0 - 6.0)) < 1.0 && bLayers > aLayers + 40.0);

    // Saved with the project: both samples, and the mix.
    setParameter (p, "mixB", 40.0f);
    juce::MemoryBlock saved;
    p.getStateInformation (saved);
    GssAudioProcessor restored;
    setUp (restored);
    restored.setStateInformation (saved.getData(), static_cast<int> (saved.getSize()));
    CHECK (waitForBuilds (restored, 1));
    const auto back = restored.getStatus();
    std::printf ("  plug-in A/B: the project (%.2f MB) reopened: A '%s', B '%s'\n", saved.getSize() / 1e6, back.text.toRawUTF8(), back.textB.toRawUTF8());
    CHECK (back.text.startsWith ("Ready: tone A") && back.textB.startsWith ("Ready: tone B") && back.builds == 1
           && restored.getOverview (GssAudioProcessor::slotB) != nullptr
           && std::abs (restored.getState().getRawParameterValue ("mixB")->load() - 40.0f) < 1e-3f);
    // The same state again: nothing analysed again.
    restored.setStateInformation (saved.getData(), static_cast<int> (saved.getSize()));
    std::this_thread::sleep_for (std::chrono::milliseconds (300));
    CHECK (restored.getStatus().builds == 1 && ! restored.getStatus().busy);

    // B's sample key: B analysed again, A kept.
    setParameter (restored, "sampleKeyB", 1.0f);  // C major, set
    CHECK (waitForBuilds (restored, 2));
    CHECK (restored.getStatus().text == back.text && restored.getStatus().textB.contains ("(set)"));

    // Presets: with both samples into a fresh instance; one with A's alone takes B out.
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_ab_presets_test");
    folder.deleteRecursively();
    const auto both = folder.getChildFile ("both.gsspreset"), onlyA = folder.getChildFile ("onlyA.gsspreset");
    juce::String error;
    CHECK (restored.savePreset (both, true, error) && alone.savePreset (onlyA, true, error));
    GssAudioProcessor fresh;
    setUp (fresh);
    CHECK (fresh.loadPreset (both, error) && waitForBuilds (fresh, 1));
    const auto presetBoth = fresh.getStatus();
    CHECK (presetBoth.text.startsWith ("Ready: tone A") && presetBoth.textB.startsWith ("Ready: tone B"));
    CHECK (fresh.loadPreset (onlyA, error) && waitForBuilds (fresh, 2));
    std::printf ("  plug-in A/B: preset with both: B '%s'; then one with A alone: B '%s', %s\n", presetBoth.textB.toRawUTF8(),
                 fresh.getStatus().textB.toRawUTF8(), fresh.hasSample (GssAudioProcessor::slotB) ? "B STILL LOADED" : "B out");
    CHECK (! fresh.hasSample (GssAudioProcessor::slotB) && fresh.getOverview (GssAudioProcessor::slotB) == nullptr
           && fresh.getStatus().text.startsWith ("Ready: tone A"));
    folder.deleteRecursively();

    // The editor's B view: B's sample, B's grains (all B: none of A's).
    setParameter (restored, "mixB", 100.0f);
    std::unique_ptr<juce::AudioProcessorEditor> base (restored.createEditor());
    auto* editor = dynamic_cast<GssAudioProcessorEditor*> (base.get());
    CHECK (editor != nullptr);
    if (editor != nullptr)
    {
        Player play { restored, {}, {} };
        editor->showSlot (GssAudioProcessor::slotB);
        play.run (40, { { 0, on (60) } });
        editor->refreshNow();
        const int shownB = editor->sampleViewOf (GssAudioProcessor::slotB).particlesShown();
        play.run (8);
        editor->refreshNow();
        const int shownA = editor->sampleViewOf (GssAudioProcessor::slotA).particlesShown();
        play.run (8);
        editor->refreshNow();
        const juce::Image image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
        const auto snapshot = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("editor_snapshot_b.png");
        snapshot.deleteFile();
        juce::FileOutputStream out (snapshot);
        juce::PNGImageFormat png;
        CHECK (out.openedOk() && png.writeImageToStream (image, out));
        std::printf ("  plug-in A/B: all B, particles in the B view %d, in the A view %d\n", shownB, shownA);
        // (stage 4: both windows shown, A over B, each its own sample's grains)
        CHECK (shownB > 0 && shownA == 0 && editor->sampleViewOf (GssAudioProcessor::slotB).slotShown() == GssAudioProcessor::slotB
               && editor->sampleViewOf (GssAudioProcessor::slotA).slotShown() == GssAudioProcessor::slotA
               && editor->sampleViewOf (GssAudioProcessor::slotA).getHeight() > 60 && editor->sampleViewOf (GssAudioProcessor::slotB).getHeight() > 60);
    }
    base = nullptr;

    // B out: A as it was (not analysed again), all of it playing.
    p.clearSample (GssAudioProcessor::slotB);
    CHECK (waitForBuilds (p, 3));
    double aOut = 0.0, bOut = 0.0;
    setParameter (p, "mixB", 100.0f);
    levels (note (p), aOut, bOut);
    std::printf ("  plug-in A/B: B out (mix still 100 %%): A %.1f dB, B %.1f\n", aOut, bOut);
    CHECK (! p.hasSample (GssAudioProcessor::slotB) && p.getStatus().textB.isEmpty() && p.getOverview (GssAudioProcessor::slotB) == nullptr
           && p.getStatus().text == aText && aOut > bOut + 40.0 && std::abs (aOut - a0) < 1.0);
}

// The power at hz of x every 10 ms (40 ms Hann).
std::vector<double> toneEnvelopeOf (const std::vector<float>& x, double rate, double hz)
{
    const int width = static_cast<int> (rate / 25), step = static_cast<int> (rate / 100);
    std::vector<double> out;
    for (std::size_t at = 0; at + static_cast<std::size_t> (width) <= x.size(); at += static_cast<std::size_t> (step))
    {
        double re = 0.0, im = 0.0;
        for (int j = 0; j < width; ++j)
        {
            const double w = 0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * j / width);
            const double v = x[at + static_cast<std::size_t> (j)] * w, a = 2.0 * juce::MathConstants<double>::pi * hz * j / rate;
            re += v * std::cos (a);
            im -= v * std::sin (a);
        }
        out.push_back (re * re + im * im);
    }
    return out;
}

// Layers and curves in the plug-in (S3-5): Classic builds the instrument again (no analysis),
// a layer count or another split analyses again (the cache keeps each), the curves' points and
// the split come back with the project and presets, a Classic render with an offset curve moves
// the bands apart, the editor shows the curves in Classic and past eight layers.
void testLayersPlugin()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "layer tones");
    CHECK (waitForBuilds (p, 1));
    const juce::String analysed = p.getStatus().text;
    // Classic: the instrument again, the analysis kept.
    setParameter (p, "layerMode", 1.0f);
    CHECK (waitForBuilds (p, 2));
    std::printf ("  plug-in layers: Classic: '%s'\n", p.getStatus().text.toRawUTF8());
    CHECK (p.getStatus().text == analysed);
    {
        Player play { p, {}, {} };
        play.run (static_cast<int> (rate) / block, { { 0, on (69) } });
        CHECK (play.finite() && play.rmsDb (static_cast<std::size_t> (0.3 * rate), play.left.size()) > -40.0);
    }
    // Eight layers: analysed again.
    setParameter (p, "layerMode", 0.0f);
    setParameter (p, "layers", 8.0f);
    CHECK (waitForBuilds (p, 3));
    CHECK (p.getOverview() != nullptr && p.getOverview()->layers == 8);
    // Another split of them: analysed again, other layers.
    const auto before = p.getOverview();
    p.splitAgain();
    CHECK (waitForBuilds (p, 4));
    const auto after = p.getOverview();
    double moved = 0.0;
    for (std::size_t i = 0; i < std::min (before->layerLevel.size(), after->layerLevel.size()); ++i)
        moved = std::max (moved, static_cast<double> (std::abs (before->layerLevel[i] - after->layerLevel[i])));
    std::printf ("  plug-in layers: 8 layers, split again (seed %d): the layers' levels moved by up to %.2f\n", p.getSplitSeed(), moved);
    CHECK (after->layers == 8 && p.getSplitSeed() == 1 && moved > 0.05);

    // The curves' points and the split saved with the project.
    p.setCurvePoints (0, { { 0.9f, 0.5f }, { 0.1f, -0.5f }, { 2.0f, 3.0f } });  // sorted, clamped
    setParameter (p, "curveVolumeTilt", 40.0f);
    const auto points = p.getCurvePoints (0);
    CHECK (points.size() == 3 && points[0].x == 0.1f && points[2].x == 1.0f && points[2].y == 1.0f);
    juce::MemoryBlock saved;
    p.getStateInformation (saved);
    GssAudioProcessor restored;
    restored.setNonRealtime (true);
    prepare (restored, rate);
    restored.setStateInformation (saved.getData(), static_cast<int> (saved.getSize()));
    CHECK (waitForBuilds (restored, 1));
    const auto back = restored.getCurvePoints (0);
    std::printf ("  plug-in layers: reopened: %zu points, split %d, %d layers, '%s'\n", back.size(), restored.getSplitSeed(),
                 restored.getOverview() != nullptr ? restored.getOverview()->layers : 0, restored.getStatus().text.toRawUTF8());
    CHECK (back.size() == 3 && std::abs (back[1].x - 0.9f) < 1e-3f && restored.getSplitSeed() == 1 && restored.getOverview() != nullptr
           && restored.getOverview()->layers == 8 && restored.getStatus().text.contains ("from the analysis cache")
           && std::abs (restored.getState().getRawParameterValue ("curveVolumeTilt")->load() - 40.0f) < 1e-3f);

    // Presets carry them too.
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_layer_presets_test");
    folder.deleteRecursively();
    const auto file = folder.getChildFile ("curves.gsspreset");
    juce::String error;
    CHECK (p.savePreset (file, false, error));
    p.setCurvePoints (0, {});
    CHECK (p.loadPreset (file, error) && p.getCurvePoints (0).size() == 3);
    folder.deleteRecursively();

    // Classic with an offset curve (tilt -1: the lower, the later; from Position 0 a band heard
    // later reads before the sample's start, silent till it gets there): the low partial (220 Hz,
    // x 0.29: 0.86 s later) comes in well after the higher one (554 Hz, x 0.44: 0.25 s); flat
    // they come in together.
    GssAudioProcessor c;
    c.setNonRealtime (true);
    prepare (c, rate);
    setParameter (c, "layerMode", 1.0f);
    setParameter (c, "shape", 1.0f);
    setParameter (c, "snap", 0.0f);
    c.loadSampleForTests (testSample (rate), rate, "classic tones");
    CHECK (waitForBuilds (c, 1));
    Player flat { c, {}, {} };
    flat.run (static_cast<int> (2.0 * rate) / block, { { 0, on (57) }, { static_cast<int> (1.5 * rate) / block, off (57) } });
    setParameter (c, "curveOffsetTilt", -100.0f);
    Player tilted { c, {}, {} };
    tilted.run (static_cast<int> (2.0 * rate) / block, { { 0, on (57) }, { static_cast<int> (1.5 * rate) / block, off (57) } });
    const auto onsetOf = [&] (const Player& x, double hz) {
        const auto e = toneEnvelopeOf (x.left, rate, hz);
        double peak = 0.0;
        for (double v : e)
            peak = std::max (peak, v);
        for (std::size_t i = 0; i < e.size(); ++i)
            if (e[i] > 0.1 * peak)
                return static_cast<double> (i) * 0.01;
        return -1.0;
    };
    const double flatGap = onsetOf (flat, 554.37) - onsetOf (flat, 220.0), tiltGap = onsetOf (tilted, 554.37) - onsetOf (tilted, 220.0);
    std::printf ("  plug-in layers: Classic, the 554 Hz partial's first sound after the 220 Hz one's: %.2f s flat, %.2f s with the offset curve\n",
                 flatGap, tiltGap);
    CHECK (std::abs (flatGap) < 0.15 && tiltGap < flatGap - 0.3);

    // The editor: the curves in Classic (and past eight layers), the layers' columns otherwise.
    std::unique_ptr<juce::AudioProcessorEditor> base (c.createEditor());
    if (auto* editor = dynamic_cast<GssAudioProcessorEditor*> (base.get()))
    {
        editor->refreshNow();
        editor->setSize (GssAudioProcessorEditor::baseWidth, GssAudioProcessorEditor::baseHeight);
        editor->refreshNow();
        const juce::Image image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
        const auto snapshot = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("editor_snapshot_curves.png");
        snapshot.deleteFile();
        juce::FileOutputStream out (snapshot);
        juce::PNGImageFormat png;
        CHECK (out.openedOk() && png.writeImageToStream (image, out));
    }
}

// The modulation sources (S3-7): the LFOs' shapes and cycles, random steps holding a cycle,
// the envelopes' stages.
void testModulationSources()
{
    gssmod::Lfo lfo;
    lfo.setShape (gssmod::LfoShape::sine);
    lfo.advance (0.25);
    const float top = lfo.value();
    lfo.setShape (gssmod::LfoShape::triangle);
    const float triangleTop = lfo.value();
    lfo.advance (0.5);  // 0.75
    const float bottom = lfo.value();
    lfo.setShape (gssmod::LfoShape::square);
    const float squareLow = lfo.value();
    lfo.setShape (gssmod::LfoShape::randomSteps);
    const float a = lfo.value();
    lfo.advance (0.1);
    const float sameCycle = lfo.value();
    lfo.advance (0.5);  // into the next cycle
    const float nextCycle = lfo.value();
    std::printf ("  modulation: sine top %.2f, triangle %.2f / %.2f, square %.0f, random steps %.2f %.2f -> %.2f\n", top, triangleTop, bottom,
                 squareLow, a, sameCycle, nextCycle);
    CHECK (std::abs (top - 1.0f) < 1e-4f && std::abs (triangleTop - 1.0f) < 1e-4f && std::abs (bottom + 1.0f) < 1e-4f && squareLow == -1.0f);
    CHECK (a == sameCycle && nextCycle != a && std::abs (nextCycle) <= 1.0f);
    {
        // Each LFO its own random sequence (2026-11-13): another index, other values; the same
        // index, the same; index 0, the sequence from before.
        gssmod::Lfo plain, zero, one, oneAgain;
        zero.seed (0);
        one.seed (1);
        oneAgain.seed (1);
        bool asBefore = true, repeats = true;
        int apart = 0;
        for (gssmod::Lfo* each : { &plain, &zero, &one, &oneAgain })
            each->setShape (gssmod::LfoShape::randomSteps);
        for (int i = 0; i < 16; ++i)
        {
            for (gssmod::Lfo* each : { &plain, &zero, &one, &oneAgain })
                each->advance (1.0);
            asBefore = asBefore && plain.value() == zero.value();
            repeats = repeats && one.value() == oneAgain.value();
            apart += one.value() != zero.value() ? 1 : 0;
        }
        std::printf ("  modulation: random LFOs: index 0 %s before, an index repeats %s, index 1 apart from index 0 in %d of 16 steps\n",
                     asBefore ? "as" : "NOT AS", repeats ? "yes" : "NO", apart);
        CHECK (asBefore && repeats && apart >= 15);
    }
    gssmod::Envelope e;
    e.noteOn();
    e.advance (0.05, 0.1, 0.2, 0.5, 0.4);
    const float halfway = e.value();
    e.advance (0.05, 0.1, 0.2, 0.5, 0.4);
    const float peak = e.value();
    e.advance (0.4, 0.1, 0.2, 0.5, 0.4);
    const float held = e.value();
    e.noteOff();
    e.advance (0.2, 0.1, 0.2, 0.5, 0.4);
    const float releasing = e.value();
    e.advance (0.3, 0.1, 0.2, 0.5, 0.4);
    std::printf ("  modulation: envelope %.2f in the attack, %.2f at its top, %.2f held, %.2f releasing, %.2f after\n", halfway, peak, held, releasing,
                 e.value());
    CHECK (std::abs (halfway - 0.5f) < 1e-3f && std::abs (peak - 1.0f) < 1e-3f && std::abs (held - 0.5f) < 1e-3f && std::abs (releasing - 0.25f) < 1e-3f
           && e.value() == 0.0f);
}

// (2026-11-28, docs/art/mod_drunk_polarity.html) Random each: every route of an LFO its own way;
// Drunk: each step near the one before; a route's two ends, as dragged on a moved control's ring
// and in MOD's list (one way, both ways, one further than the other).
void testRouteRanges()
{
    using gssmod::Source;
    const int lfo1 = static_cast<int> (Source::lfo1), env1 = static_cast<int> (Source::env1);
    {
        // The LFO alone.
        gssmod::Lfo each;
        each.seed (0);
        each.setShape (gssmod::LfoShape::randomEach);
        int apart = 0;
        for (int i = 0; i < 16; ++i)
        {
            each.advance (1.0);
            apart += each.valueFor (0) != each.valueFor (1) && each.valueFor (1) != each.valueFor (7) ? 1 : 0;
        }
        each.setShape (gssmod::LfoShape::randomSteps);
        const bool together = each.valueFor (0) == each.valueFor (5) && each.valueFor (3) == each.value();
        float drunkWidest = 0.0f, plainWidest = 0.0f;
        for (const bool drunk : { true, false })
        {
            gssmod::Lfo l;
            l.seed (2);
            l.setShape (gssmod::LfoShape::randomEach);
            l.setDrunk (drunk);
            l.advance (1.0);  // (the draws made while it was seeded, before it was drunk: past)
            l.advance (1.0);
            float was0 = l.valueFor (0), was9 = l.valueFor (9);
            for (int i = 0; i < 300; ++i)
            {
                l.advance (1.0);
                float& widest = drunk ? drunkWidest : plainWidest;
                widest = std::max ({ widest, std::abs (l.valueFor (0) - was0), std::abs (l.valueFor (9) - was9) });
                was0 = l.valueFor (0);
                was9 = l.valueFor (9);
            }
        }
        // (a note starting a drunk walk: from somewhere new, then near it again)
        gssmod::Lfo r;
        r.seed (1);
        r.setShape (gssmod::LfoShape::randomSteps);
        r.setDrunk (true);
        r.advance (0.5);
        const float before = r.value();
        r.restart();
        const float started = r.value();
        r.advance (1.0);
        const bool nearAfter = std::abs (r.value() - started) <= gssmod::drunkStep + 1.0e-5f;
        {
            gssmod::Lfo old;
            old.seed (1);
            old.setShape (gssmod::LfoShape::randomSteps);
            std::uint64_t s = 0x9e3779b97f4a7c15ull + 1ull * 0xd1b54a32d192ed03ull;
            const auto drawn = [&s] {
                s = s * 6364136223846793005ull + 1442695040888963407ull;
                return static_cast<float> (static_cast<double> (s >> 11) * (2.0 / 9007199254740992.0) - 1.0);
            };
            // (seed draws twice: what it reads is the first draw, the second waits as the next)
            float expected = drawn(), waiting = drawn();
            bool same = old.value() == expected;
            for (int i = 0; i < 24; ++i)
            {
                old.advance (1.0);
                expected = waiting;
                waiting = drawn();
                same = same && old.value() == expected;
            }
            CHECK (same);  // (Drunk off: an old project's random LFOs as they were)
        }
        std::printf ("  random each: two routes apart in %d of 16 steps; Random steps together %s; the widest step drunk %.3f (at most %.3f), "
                     "not %.3f; a note's walk from %.2f to %.2f, on near it %s\n",
                     apart, together ? "yes" : "NO", drunkWidest, gssmod::drunkStep, plainWidest, before, started, nearAfter ? "yes" : "NO");
        CHECK (apart >= 15 && together && drunkWidest <= gssmod::drunkStep + 1.0e-5f && plainWidest > 1.0f && nearAfter && before != started);
    }
    {
        // A route's ends: an LFO's either side of the control, the others' up from it; back and forth.
        const auto near = [] (float a, float b) { return std::abs (a - b) < 1.0e-5f; };
        const auto e = gssmod::routeEnds (lfo1, 0.0f, 0.3f);
        const auto s = gssmod::routeFromEnds (lfo1, 0.0f, 0.4f);  // (one way: up from the control)
        const auto u = gssmod::routeFromEnds (env1, -0.2f, 0.5f);
        const auto ue = gssmod::routeEnds (env1, u.offset, u.depth);
        const auto wide = gssmod::routeFromEnds (env1, -1.0f, 1.0f);  // (no more than the whole way)
        const auto back = gssmod::routeAsDefault (lfo1, 0.2f, 0.2f), envBack = gssmod::routeAsDefault (env1, -0.2f, 0.7f);
        gsseditor::RangeDrag d;
        d.part = gsseditor::RangeDrag::lowest;
        d.a = -0.3f;
        d.b = 0.3f;
        const auto snapped = d.to (lfo1, 0.012f);
        d.part = gsseditor::RangeDrag::middle;
        d.from = 0.0f;
        const auto moved = d.to (lfo1, 0.9f);  // (the width kept: as far as the higher end can go)
        // (an envelope's: no wider than the whole way; the end dragged goes, the other follows)
        d.part = gsseditor::RangeDrag::lowest;
        d.a = 0.0f;
        d.b = 0.8f;
        const auto pulled = gssmod::routeEnds (env1, d.to (env1, -0.6f).offset, d.to (env1, -0.6f).depth);
        CHECK (near (pulled.atLowest, -0.6f) && near (pulled.atHighest, 0.4f));
        CHECK (near (e.atLowest, -0.3f) && near (e.atHighest, 0.3f) && near (s.offset, 0.2f) && near (s.depth, 0.2f));
        CHECK (near (u.offset, -0.2f) && near (u.depth, 0.7f) && near (ue.atLowest, -0.2f) && near (ue.atHighest, 0.5f));
        CHECK (near (wide.offset, -1.0f) && near (wide.depth, 1.0f) && near (back.offset, 0.0f) && near (back.depth, 0.2f) && near (envBack.offset, 0.0f)
               && near (envBack.depth, 0.7f));
        CHECK (near (snapped.offset, 0.15f) && near (snapped.depth, 0.15f) && near (moved.offset, 0.7f) && near (moved.depth, 0.3f));
    }

    // The plug-in: two routes of LFO 1 at Random each part ways; at Random steps they move together;
    // a route's offset adds itself whatever its source does.
    const double rate = 48000.0;
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    p.loadSampleForTests (testSample (44100.0), 44100.0, "test tones");
    CHECK (waitForBuilds (p, 1));
    setParameter (p, "lfo1Rate", 20.0f);
    setParameter (p, "lfo1Shape", 5.0f);  // Random each
    const int toPosition = p.addRoute (lfo1, gssmod::position, 0.3f), toSpray = p.addRoute (lfo1, gssmod::spray, 0.3f);
    CHECK (toPosition >= 0 && toSpray >= 0);
    Player play { p, {}, {} };
    int apart = 0, together = 0;
    for (int b = 0; b < 120; ++b)
    {
        play.run (1);
        apart += std::abs (p.routeNowAdds (toPosition) - p.routeNowAdds (toSpray)) > 1.0e-4f ? 1 : 0;
    }
    setParameter (p, "lfo1Shape", 3.0f);  // Random steps
    for (int b = 0; b < 120; ++b)
    {
        play.run (1);
        together += std::abs (p.routeNowAdds (toPosition) - p.routeNowAdds (toSpray)) < 1.0e-6f ? 1 : 0;
    }
    const int fromEnv = p.addRoute (env1, gssmod::density, 0.1f);
    p.setRouteRange (fromEnv, -0.2f, 0.0f);
    play.run (2);
    const float densityAdds = p.targetOffset (gssmod::density);
    std::printf ("  random each in the plug-in: two routes apart in %d of 120 blocks; random steps together in %d of 120; an offset alone adds %.3f\n", apart,
                 together, densityAdds);
    CHECK (apart >= 100 && together == 120 && std::abs (densityAdds + 0.2f) < 1.0e-4f);
    p.removeRoute (fromEnv);

    // The editor: a moved control with one route wears handles at its range's two ends; with two, none.
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* ed = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    CHECK (ed != nullptr);
    if (ed == nullptr)
        return;
    const auto settle = [&] {
        for (int i = 0; i < 14; ++i)
            ed->refreshNow();
    };
    ed->showPage (0);
    settle();
    const int bothShown = ed->rangeGripsShownForTests();
    const int fromEnv2 = p.addRoute (env1, gssmod::position, 0.2f);
    settle();
    const int oneShown = ed->rangeGripsShownForTests();
    const bool onSpray = ed->rangeGripForTests (toSpray) != nullptr && ed->rangeGripForTests (toPosition) == nullptr;
    p.removeRoute (fromEnv2);
    settle();
    std::printf ("  range handles on MAIN: %d with a route on Position and one on Spray; %d once Position has two (on Spray: %s)\n", bothShown, oneShown,
                 onSpray ? "yes" : "NO");
    CHECK (bothShown == 2 && oneShown == 1 && onSpray);
    const auto routeOf = [&] (int slot) {
        for (const auto& r : p.routes())
            if (r.slot == slot)
                return r;
        return GssAudioProcessor::Route {};
    };
    const auto press = [] (juce::Component& c, juce::Point<float> at, juce::Point<float> down, int clicks, bool dragged) {
        const auto now = juce::Time::getCurrentTime();
        return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier), 1.0f, 0.0f,
                                 0.0f, 0.0f, 0.0f, &c, &c, now, down, now, clicks, dragged);
    };
    if (auto* g = ed->rangeGripForTests (toSpray))
    {
        // Its higher end dragged further up from the control (as far as the knob goes): -30 .. +up
        // (both ways, one further).
        const auto ends = g->ends();
        const float up = std::min (0.6f, 1.0f - g->base - 0.01f);
        const auto high = g->at (g->base + ends.atHighest), to = g->at (g->base + up);
        const bool hits = g->hitTest (juce::roundToInt (high.x), juce::roundToInt (high.y));
        g->mouseDown (press (*g, high, high, 1, false));
        g->mouseDrag (press (*g, to, high, 1, true));
        g->mouseUp (press (*g, to, high, 1, true));
        const auto r1 = routeOf (toSpray);
        const auto e1 = gssmod::routeEnds (lfo1, r1.offset, r1.depth);
        // Its lower end dragged onto the control: one way, 0 .. +50 %.
        settle();
        const auto low = g->at (g->base + e1.atLowest), onIt = g->at (g->base + 0.004f);
        g->mouseDown (press (*g, low, low, 1, false));
        g->mouseDrag (press (*g, onIt, low, 1, true));
        g->mouseUp (press (*g, onIt, low, 1, true));
        const auto r2 = routeOf (toSpray);
        const auto e2 = gssmod::routeEnds (lfo1, r2.offset, r2.depth);
        // Double click: an LFO's way again, the width kept (either side, 25 %).
        settle();
        const auto mid = g->at (g->base + 0.25f);
        g->mouseDoubleClick (press (*g, mid, mid, 2, false));
        const auto r3 = routeOf (toSpray);
        std::printf ("  a ring's handles (the knob at %.2f): the higher end pressed %s, dragged to +%.2f: %.2f .. %.2f; the lower onto the control: %.2f .. %.2f; "
                     "double click: offset %.2f, depth %.2f; away from them the knob takes the mouse: %s\n",
                     g->base, hits ? "on it" : "NOT ON IT", up, e1.atLowest, e1.atHighest, e2.atLowest, e2.atHighest, r3.offset, r3.depth,
                     g->hitTest (juce::roundToInt (g->centre.x), juce::roundToInt (g->centre.y)) ? "NO" : "yes");
        CHECK (up > 0.2f && hits && std::abs (e1.atLowest + 0.3f) < 0.02f && std::abs (e1.atHighest - up) < 0.02f);
        CHECK (std::abs (e2.atLowest) < 1.0e-5f && std::abs (e2.atHighest - up) < 0.02f);
        CHECK (std::abs (r3.offset) < 1.0e-4f && std::abs (r3.depth - 0.5f * e2.atHighest) < 0.02f);
        CHECK (! g->hitTest (juce::roundToInt (g->centre.x), juce::roundToInt (g->centre.y)));
    }
    else
        CHECK (false);

    // MOD's list: a row's range, its lower end dragged onto the control (one way).
    ed->showPage (2);
    settle();
    gsseditor::RouteRange* row = nullptr;
    const std::function<void (juce::Component&)> find = [&] (juce::Component& parent) {
        for (auto* child : parent.getChildren())
        {
            if (child->getComponentID() == "mod" + juce::String (toPosition + 1) + "Range")
                row = dynamic_cast<gsseditor::RouteRange*> (child);
            find (*child);
        }
    };
    find (*editor);
    if (row != nullptr && row->isVisible() && row->getWidth() > 40)
    {
        const auto ends = gssmod::routeEnds (lfo1, routeOf (toPosition).offset, routeOf (toPosition).depth);
        const juce::Point<float> low (row->xOf (ends.atLowest), static_cast<float> (row->getHeight()) * 0.5f), onIt (row->xOf (0.005f), low.y);
        row->mouseDown (press (*row, low, low, 1, false));
        row->mouseDrag (press (*row, onIt, low, 1, true));
        row->mouseUp (press (*row, onIt, low, 1, true));
        const auto r = routeOf (toPosition);
        const auto e = gssmod::routeEnds (lfo1, r.offset, r.depth);
        settle();
        std::printf ("  a row's range: dragged to %.2f .. %.2f, said \"%s\"\n", e.atLowest, e.atHighest, gsseditor::routeRangeText (lfo1, r.offset, r.depth).toRawUTF8());
        CHECK (std::abs (e.atLowest) < 1.0e-5f && std::abs (e.atHighest - 0.3f) < 0.01f);
    }
    else
        CHECK (false);
}

// The voice and the modulation in the plug-in (S3-6, S3-7): a macro through the matrix makes
// it mono (width 0); pitch bend moves the pitch (continuous, or by scale steps); low latency
// starts notes sooner; speed sync moves the playhead at the sample's length over the bars;
// jump on the beat brings it back.
void testVoiceModPlugin()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    setParameter (p, "snap", 0.0f);
    setParameter (p, "align", 2.0f);
    setParameter (p, "shape", 1.0f);  // tiles: exact pitch
    juce::AudioBuffer<float> tone (2, static_cast<int> (6.0 * rate));
    for (int i = 0; i < tone.getNumSamples(); ++i)
    {
        const auto v = static_cast<float> (0.3 * std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * i / rate));
        tone.setSample (0, i, v);
        tone.setSample (1, i, 0.6f * v);  // (stereo: sides to make mono)
    }
    p.loadSampleForTests (tone, rate, "bend tone");
    CHECK (waitForBuilds (p, 1));
    const int second = static_cast<int> (rate) / block;

    // Macro 1 at 100 % into width at -50 %: width 0, mono.
    setParameter (p, "macro1", 100.0f);
    setParameter (p, "mod1Source", static_cast<float> (gssmod::Source::macro1));
    setParameter (p, "mod1Target", static_cast<float> (gssmod::width));
    setParameter (p, "mod1Depth", -50.0f);
    {
        Player play { p, {}, {} };
        play.run (second, { { 0, on (69) } });
        double side = 0.0, all = 0.0;
        for (std::size_t i = static_cast<std::size_t> (0.5 * rate); i < play.left.size(); ++i)
        {
            side += std::pow (play.left[i] - play.right[i], 2.0);
            all += std::pow (play.left[i], 2.0);
        }
        std::printf ("  plug-in mod: macro -> width: sides %.1e of the whole\n", side / std::max (all, 1e-30));
        CHECK (all > 0.0 && side < 1e-10 * all);
        play.run (second / 2, { { 0, off (69) } });
    }
    setParameter (p, "mod1Depth", 0.0f);

    // Pitch bend: full up at a range of 2 semitones, continuous: 440 -> 494 Hz; in scale steps
    // (C major, 2 st x 7 / 12 -> 1 step: A to B, 2 semitones): the same here.
    const auto bent = [&] (bool steps) {
        setParameter (p, "bendSteps", steps ? 1.0f : 0.0f);
        Player play { p, {}, {} };
        play.run (second, { { 0, juce::MidiMessage::pitchWheel (1, 16383) }, { 0, on (60) } });  // (the root: the tone as it is)
        const double hz = play.dominantHz (static_cast<std::size_t> (0.4 * rate), play.left.size(), rate);
        play.run (second, { { 0, off (60) }, { 0, juce::MidiMessage::pitchWheel (1, 8192) } });
        return hz;
    };
    const double continuous = bent (false), stepped = bent (true);
    std::printf ("  plug-in mod: pitch bend up 2 st: %.1f Hz continuous, %.1f Hz in scale steps (494 expected); the source %.2f\n", continuous, stepped,
                 p.sourceValue (static_cast<int> (gssmod::Source::pitchBend)));
    CHECK (std::abs (continuous - 493.9) < 3.0 && std::abs (stepped - 493.9) < 3.0);

    // Low latency: the note's first sound 64 samples after its note-on, not 256 (plus the output
    // limiter's look-ahead, 72 and 24 samples at 48 kHz).
    const auto firstSound = [&] (bool low) {
        setParameter (p, "lowLatency", low ? 1.0f : 0.0f);
        Player play { p, {}, {} };
        play.run (8, { { 0, on (69) } });
        std::size_t first = 0;
        while (first < play.left.size() && play.left[first] == 0.0f)
            ++first;
        play.run (second, { { 0, off (69) } });
        return static_cast<int> (first) - 10;  // (the note-on at sample 10 of its block)
    };
    const int normal = firstSound (false), low = firstSound (true);
    std::printf ("  plug-in voice: a note's first sound %d samples after its note-on, %d with low latency\n", normal, low);
    const int ahead = GssAudioProcessor::limiterLength (false, rate) - 1, aheadLow = GssAudioProcessor::limiterLength (true, rate) - 1;
    CHECK (normal >= 256 + ahead && normal < 256 + ahead + 64 && low >= 64 + aheadLow && low < 128 + aheadLow);
    CHECK (std::abs (normal - p.getLatencySamples()) <= 2);  // the latency reported is the delay applied
    setParameter (p, "lowLatency", 0.0f);

    // Speed sync: 6 s of sample in 4 bars at 120 bpm (8 s): 0.75 s a second.
    setParameter (p, "speedSync", 1.0f);
    setParameter (p, "speedBars", 4.0f);
    {
        Player play { p, {}, {} };
        play.run (second, { { 0, on (69) } });
        const double at1 = p.getPlayheads().main;
        play.run (second);
        const double at2 = p.getPlayheads().main;
        std::printf ("  plug-in voice: speed sync: the playhead moves %.3f s a second (0.75 expected)\n", at2 - at1);
        CHECK (std::abs ((at2 - at1) - 0.75) < 0.02);
        play.run (second, { { 0, off (69) } });
    }
    setParameter (p, "speedSync", 0.0f);
    // Jump on the beat, every beat (0.5 s at 120 bpm): never far from the start.
    setParameter (p, "beatJump", 1.0f);
    setParameter (p, "beatJumpEvery", 6.0f);  // (1 beat)
    {
        Player play { p, {}, {} };
        double furthest = 0.0;
        play.run (4, { { 0, on (69) } });
        for (int k = 0; k < 2 * second / 8; ++k)
        {
            play.run (8);
            furthest = std::max (furthest, p.getPlayheads().main);
        }
        std::printf ("  plug-in voice: jump on every beat: the playhead at most %.2f s from the start in 2 s\n", furthest);
        CHECK (furthest < 0.75);
    }
    setParameter (p, "beatJump", 0.0f);

    // The editor's Voice and Mod pages.
    std::unique_ptr<juce::AudioProcessorEditor> base (p.createEditor());
    if (auto* editor = dynamic_cast<GssAudioProcessorEditor*> (base.get()))
        for (int page = 1; page <= 2; ++page)
        {
            editor->showPage (page);
            editor->refreshNow();
            const juce::Image image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
            const auto snapshot = juce::File::getSpecialLocation (juce::File::currentExecutableFile)
                                      .getSiblingFile (page == 1 ? "editor_snapshot_voice.png" : "editor_snapshot_mod.png");
            snapshot.deleteFile();
            juce::FileOutputStream out (snapshot);
            juce::PNGImageFormat png;
            CHECK (out.openedOk() && png.writeImageToStream (image, out));
        }
}

// Review fixes (S3-3 .. S3-7): the mod envelopes follow the key going back to an older held one;
// a project saved just after it is restored keeps its sample; another sample rate after the
// sample's file has gone still plays it (from the copy kept losslessly).
void testReviewFixes()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_review_fixes.wav");
    {
        const auto audio = testSample (rate);
        file.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (new juce::FileOutputStream (file), rate, 2, 24, {}, 0));
        CHECK (writer != nullptr && writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples()));
    }
    p.loadSample (file);
    CHECK (waitForBuilds (p, 1));
    // Env 1: C held, D pressed and let go (back to C): the envelope starts again, not released.
    setParameter (p, "env1Sustain", 80.0f);
    {
        Player play { p, {}, {} };
        const int tenth = static_cast<int> (rate) / block / 10;
        play.run (3 * tenth, { { 0, on (60) } });
        play.run (3 * tenth, { { 0, on (62) } });
        play.run (5 * tenth, { { 0, off (62) } });
        const float back = p.sourceValue (static_cast<int> (gssmod::Source::env1));
        play.run (8 * tenth, { { 0, off (60) } });
        const float released = p.sourceValue (static_cast<int> (gssmod::Source::env1));
        std::printf ("  review fixes: Env 1 after going back to the held key %.2f, after letting it go too %.2f\n", back, released);
        CHECK (back > 0.7f && released < 0.2f);
    }
    // Saved just after restoring: the sample is in it.
    juce::MemoryBlock saved;
    p.getStateInformation (saved);
    GssAudioProcessor restored;
    prepare (restored, rate);
    restored.setStateInformation (saved.getData(), static_cast<int> (saved.getSize()));
    juce::MemoryBlock again;
    restored.getStateInformation (again);  // (before its analysis thread reached the sample)
    std::printf ("  review fixes: state %.2f MB, saved again at once %.2f MB\n", saved.getSize() / 1e6, again.getSize() / 1e6);
    CHECK (saved.getSize() > 100000 && again.getSize() + 1000 > saved.getSize());
    // The file gone, then another rate: still plays (from the kept copy).
    CHECK (waitForBuilds (restored, 1));
    file.deleteFile();
    restored.releaseResources();
    prepare (restored, 44100.0);
    CHECK (waitForBuilds (restored, 2));
    std::printf ("  review fixes: the file deleted, at 44.1 kHz: '%s'\n", restored.getStatus().text.toRawUTF8());
    CHECK (restored.getStatus().text.startsWith ("Ready") && restored.getStatus().text.contains ("44.1 kHz"));
}

// A sample loaded (or dropped) while another is still being analysed: that analysis stops,
// only the new one completes.
void testNewLoadCancels()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    setParameter (p, "keyRoot", 9.0f);
    const auto piece = testSample (rate);
    juce::AudioBuffer<float> longer (2, piece.getNumSamples() * 8);  // 32 s: seconds of analysis
    for (int i = 0; i < 8; ++i)
        for (int c = 0; c < 2; ++c)
            longer.copyFrom (c, i * piece.getNumSamples(), piece, c, 0, piece.getNumSamples());
    p.loadSampleForTests (longer, rate, "long");
    for (int i = 0; i < 2000 && ! p.getStatus().text.startsWith ("Analysing"); ++i)
        std::this_thread::sleep_for (std::chrono::milliseconds (1));
    const auto started = std::chrono::steady_clock::now();
    p.loadSampleForTests (piece, rate, "short");
    CHECK (waitForBuilds (p, 1));
    const double seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - started).count();
    std::this_thread::sleep_for (std::chrono::milliseconds (300));
    std::printf ("  plug-in: a load during another's analysis: '%s' ready after %.2f s, %d build(s)\n", p.getStatus().text.toRawUTF8(), seconds,
                 p.getStatus().builds);
    CHECK (p.getStatus().builds == 1 && p.getStatus().text.startsWith ("Ready: short") && p.getOverview() != nullptr
           && std::abs (p.getOverview()->seconds - 4.0) < 0.01);
}

void testHostOddities()
{
    // Blocks before prepareToPlay: silence, nothing breaks.
    {
        GssAudioProcessor p;
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        midi.addEvent (on (60), 0);
        p.processBlock (buffer, midi);
        CHECK (buffer.getMagnitude (0, 512) == 0.0f);
    }
    // Blocks larger than prepared, SysEx among the notes.
    GssAudioProcessor p;
    prepare (p, 48000.0);
    setParameter (p, "keyRoot", 9.0f);
    p.loadSampleForTests (testSample (48000.0), 48000.0, "test tones");
    CHECK (waitForBuilds (p, 1));
    std::vector<float> l, r;
    for (int b = 0; b < 20; ++b)
    {
        juce::AudioBuffer<float> buffer (2, 2048);
        juce::MidiBuffer midi;
        if (b == 0)
        {
            const juce::uint8 sysex[] = { 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7f, 0x00, 0x41 };
            midi.addEvent (juce::MidiMessage::createSysExMessage (sysex, static_cast<int> (sizeof sysex)), 5);
            midi.addEvent (on (69), 100);
        }
        p.processBlock (buffer, midi);
        l.insert (l.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + 2048);
    }
    double sum = 0.0;
    for (std::size_t i = 12000; i < l.size(); ++i)
        sum += static_cast<double> (l[i]) * l[i];
    CHECK (10.0 * std::log10 (sum / static_cast<double> (l.size() - 12000) + 1e-30) > -40.0);
}

// Attack protection through the whole plug-in: noise hits every 0.25 s over a tone, played with
// the widest spray. With protection the hits stay where they were (the output's transient
// envelope folded over 0.25 s has a sharp peak); without it they scatter (the folded envelope
// flattens). How sharp: the folded envelope's peak over its mean.
void testProtectPlugin()
{
    const double rate = 48000.0;
    const auto sharpness = [&] (float protectPercent) {
        GssAudioProcessor p;
        p.setNonRealtime (true);
        prepare (p, rate);
        setParameter (p, "spray", static_cast<float> (gss::Instrument::maxSpraySec));
        setParameter (p, "transientProtect", protectPercent);
        setParameter (p, "fixedSeed", 1.0f);
        p.loadSampleForTests (testSample (rate), rate, "hits");
        CHECK (waitForBuilds (p, 1));
        Player play { p, {}, {} };
        const int second = static_cast<int> (rate) / block;
        play.run (3 * second, { { 0, on (69) } });
        // The output's high frequencies (a first difference: the hits, not the 220 Hz tone) in
        // 2.5 ms frames from 0.5 s to 2.9 s, folded over 0.25 s (100 frames).
        const int frame = 120, period = 100;
        std::vector<double> folded (period, 0.0);
        const auto from = static_cast<std::size_t> (0.5 * rate), to = static_cast<std::size_t> (2.9 * rate);
        for (std::size_t i = from; i < to; ++i)
        {
            const double d = static_cast<double> (play.left[i]) - play.left[i - 1];
            folded[((i - from) / frame) % period] += d * d;
        }
        const double mean = std::accumulate (folded.begin(), folded.end(), 0.0) / period;
        return *std::max_element (folded.begin(), folded.end()) / std::max (mean, 1e-30);
    };
    // The attacks keep (1 - protection)^3 of the spray: 0.05 s at 50 %, 0.17 s at 25 %. (A plain
    // 1 - protection measured 33.0, 8.2, 5.6, 4.1, 3.3, 3.4 here: from about 50 % down as
    // scattered as at 0 %, the knob's effect all between 90 and 100 %.) The middle now still
    // holds them: 50 % well above 0 %, the steps down even.
    const float amounts[] { 100.0f, 80.0f, 65.0f, 50.0f, 25.0f, 0.0f };
    double s[6] {};
    for (int i = 0; i < 6; ++i)
        s[i] = sharpness (amounts[i]);
    std::printf ("  protect attacks (spray %.1f s): folded hit envelope peak / mean %.1f at 100 %%, %.1f at 80, %.1f at 65, %.1f at 50, "
                 "%.1f at 25, %.1f at 0\n", gss::Instrument::maxSpraySec, s[0], s[1], s[2], s[3], s[4], s[5]);
    CHECK (s[0] > 4.0 * s[5] && s[0] > s[1] && s[1] > s[2] && s[2] > s[3] && s[3] > 1.4 * s[5]);  // (25 % and 0 % too close to order)
}

// (2026-11-30, docs/art/envelope_grain_views.html) ENVELOPE's line: its beads span the line, the
// top at the attack's end, sustain's height held; a held note's mark moves along Attack then rests
// in the held stretch, let go it goes on into Release as its level falls, and is gone with no note.
// EACH GRAIN's window: a grain's envelope peaks where skew puts it (every shape); grains are born
// only while a note sounds, and are gone a life after it ends; the window paints without a note.
void testGlimpses()
{
    gssui::EnvelopeLine line;
    line.setBounds (0, 0, 322, 26);
    gssui::EnvelopeLine::Shape shape;
    shape.attack = 0.1;
    shape.decay = 0.2;
    shape.sustain = 0.5f;
    shape.release = 1.0;
    line.set (shape, {});
    const auto pts = line.pointsForTests();
    float top = 1.0e9f, topX = 0.0f;
    for (const auto& p : pts)
        if (p.y < top)
        {
            top = p.y;
            topX = p.x;
        }
    const bool noMark = line.markForTests().x < 0.0f;
    line.set (shape, { true, 0.05, false, 0.5f });
    const float early = line.markForTests().x;
    line.set (shape, { true, 0.6, false, 0.5f });
    const float held = line.markForTests().x;
    line.set (shape, { true, 0.7, true, 0.5f });
    const float letGo = line.markForTests().x;
    line.set (shape, { true, 1.0, true, 0.25f });
    const float falling = line.markForTests().x;
    line.set (shape, {});
    const bool goneAfter = line.markForTests().x < 0.0f;
    std::printf ("  envelope line: %d beads, top at x %.0f (y %.1f), marks: none %s, attack %.0f, held %.0f, let go %.0f, falling %.0f, after: %s\n",
                 static_cast<int> (pts.size()), topX, top, noMark ? "yes" : "NO", early, held, letGo, falling, goneAfter ? "none" : "STILL");
    CHECK (pts.size() > 60 && pts.front().x < 12.0f && pts.back().x > 310.0f && noMark && goneAfter);
    CHECK (topX > pts.front().x && topX < 160.0f && early > 0.0f && early < topX && held > topX && letGo >= held && falling > letGo);

    bool peaks = true;
    for (int sh = 0; sh <= static_cast<int> (gss::GrainEnvelope::reversed); ++sh)
        for (const float skew : { -0.8f, 0.0f, 0.8f })
        {
            const auto shape8 = static_cast<gss::GrainEnvelope> (sh);
            const float peak = 0.5f + 0.4f * skew;
            float best = -1.0f, at = 0.0f;
            for (int i = 0; i <= 400; ++i)
                if (const float v = gss::GrainEngine::envelopeAt (shape8, i / 400.0f, peak); v > best)
                {
                    best = v;
                    at = i / 400.0f;
                }
            // (the symmetric shapes peak at `peak`; percussive and reversed where their own peak is moved to)
            if (sh <= static_cast<int> (gss::GrainEnvelope::trapezoid) && sh != static_cast<int> (gss::GrainEnvelope::trapezoid))
                peaks = peaks && std::abs (at - peak) < 0.02f;
            peaks = peaks && best > 0.95f && best <= 1.0001f && gss::GrainEngine::envelopeAt (shape8, 0.0f, peak) < 0.05f;
        }
    gssui::GrainGlimpse glimpse;
    glimpse.setBounds (0, 0, 290, 80);
    gssui::GrainGlimpse::Look look;
    look.skewRandom = 0.3f;
    look.lengthJitter = 0.3f;
    look.volumeDb = 6.0f;
    look.reverse = 0.5f;
    look.octave = 0.3f;
    look.pan = 0.5f;
    double t = 10.0;
    for (int i = 0; i < 30; ++i, t += 1.0 / 60.0)
        glimpse.set (look, false, t);
    const int idle = glimpse.ghostsForTests();
    for (int i = 0; i < 60; ++i, t += 1.0 / 60.0)
        glimpse.set (look, true, t);
    const int playing = glimpse.ghostsForTests();
    for (int i = 0; i < 70; ++i, t += 1.0 / 60.0)
        glimpse.set (look, false, t);
    const int after = glimpse.ghostsForTests();
    juce::Image im (juce::Image::ARGB, 290, 80, true);
    {
        juce::Graphics g (im);
        glimpse.paint (g);
        glimpse.paintLine (g, { 0.0f, 0.0f, 290.0f, 20.0f }, 1.0f);
    }
    std::printf ("  grain window: peaks where skew puts them %s; grains idle %d, a second of a note %d, %.1f s after %d\n", peaks ? "yes" : "NO", idle, playing,
                 70.0 / 60.0, after);
    CHECK (peaks && idle == 0 && playing >= 6 && playing <= 14 && after == 0);
}

// (2026-11-30, the user) Noise snap merged into Tune noise, Follow gone. A state from before:
// Tune noise the larger of its own and a quarter of Noise snap; a route that moved Noise snap (the
// slot Tune noise has now) a quarter as far, the others as they were; a macro's link to Noise snap
// one to Tune noise over a quarter of the way (unless Tune noise was held too), one to Follow let
// go; Follow, Noise snap and the two of stage 4 gone from the state. A state of now (no Noise
// snap in it): its routes to Tune noise as they were. Neither knob a parameter any more. The
// spectrum view's audition: a press sounds the note, another press moves to the new one (another
// pitch), a release stops it; many presses with no block between and then a release: silence
// (nothing dropped); a press while nothing is loaded sounds once the sample is ready; a note the
// keyboard holds is left to it (the audition's release does not end it).
void testNoiseTuneMergeAndAudition()
{
    const double rate = 48000.0;
    struct Back
    {
        double tune = -1.0, depth1 = 0.0, offset1 = 0.0, depth2 = 0.0;
        std::vector<gss::MacroLinks::Link> links;
        bool oldLeft = true;
    };
    // (old: the state written as one of before, Noise snap in it; links: (macro, id, from, to))
    const auto back = [] (bool old, double snap, double tune, std::initializer_list<std::tuple<int, const char*, double, double>> links) {
        GssAudioProcessor p;
        auto xml = p.getState().copyState().createXml();
        const auto put = [&] (const char* id, double value) {
            auto* node = xml->getChildByAttribute ("id", id);
            if (node == nullptr)
            {
                node = xml->createNewChildElement ("PARAM");
                node->setAttribute ("id", id);
            }
            node->setAttribute ("value", value);
        };
        if (old)
        {
            put ("noiseSnap", snap);
            put ("follow", 60.0);
            put ("noiseFollow", 30.0);
        }
        put ("noiseTune", tune);
        put ("mod1Target", static_cast<double> (gssmod::noiseTune));
        put ("mod1Depth", 80.0);
        put ("mod1Offset", 20.0);
        put ("mod2Target", static_cast<double> (gssmod::width));
        put ("mod2Depth", 80.0);
        if (links.size() > 0)
        {
            auto* macros = xml->getChildByName (gss::MacroLinks::treeId);
            if (macros == nullptr)
                macros = xml->createNewChildElement (gss::MacroLinks::treeId.toString());
            for (const auto& [m, id, from, to] : links)
            {
                auto* l = macros->createNewChildElement ("LINK");
                l->setAttribute ("macro", m);
                l->setAttribute ("id", id);
                l->setAttribute ("from", from);
                l->setAttribute ("to", to);
            }
        }
        juce::MemoryBlock block;
        juce::AudioProcessor::copyXmlToBinary (*xml, block);
        p.setStateInformation (block.getData(), static_cast<int> (block.getSize()));
        Back b;
        b.tune = p.getState().getRawParameterValue ("noiseTune")->load();
        b.depth1 = p.getState().getRawParameterValue ("mod1Depth")->load();
        b.offset1 = p.getState().getRawParameterValue ("mod1Offset")->load();
        b.depth2 = p.getState().getRawParameterValue ("mod2Depth")->load();
        for (int m = 0; m < gssmod::numMacros; ++m)
            for (const auto& l : p.macroLinksOf (m))
                b.links.push_back (l);
        const auto saved = p.getState().copyState();
        b.oldLeft = false;
        for (const char* id : { "noiseSnap", "follow", "noiseFollow", "transientFollow" })
            b.oldLeft = b.oldLeft || saved.getChildWithProperty ("id", id).isValid();
        return b;
    };
    {
        GssAudioProcessor p;
        CHECK (p.getState().getParameter ("follow") == nullptr && p.getState().getParameter ("noiseSnap") == nullptr
               && p.getState().getParameter ("noiseTune") != nullptr);
        CHECK (juce::String (gssmod::targetId (gssmod::noiseTune)) == "noiseTune" && juce::String (gssmod::targetName (gssmod::noiseTune)) == "Tune noise");
        const auto snapOnly = back (true, 100.0, 0.0, { { 0, "noiseSnap", 0.0, 1.0 }, { 1, "follow", 0.0, 1.0 } });
        const auto both = back (true, 40.0, 60.0, { { 0, "noiseSnap", 0.0, 1.0 }, { 2, "noiseTune", 0.2, 0.6 } });
        const auto now = back (false, 0.0, 30.0, {});
        std::printf ("  Noise snap into Tune noise: snap 100 / tune 0 -> %.1f %%, snap 40 / tune 60 -> %.1f %%; its route depth 80 -> %.1f, offset 20 -> "
                     "%.1f, another's %.1f; a state of now: tune %.1f, its route %.1f / %.1f; links %d, %d; old ids left: %s\n",
                     snapOnly.tune, both.tune, snapOnly.depth1, snapOnly.offset1, snapOnly.depth2, now.tune, now.depth1, now.offset1,
                     static_cast<int> (snapOnly.links.size()), static_cast<int> (both.links.size()),
                     snapOnly.oldLeft || both.oldLeft || now.oldLeft ? "YES" : "none");
        CHECK (std::abs (snapOnly.tune - 25.0) < 0.01 && std::abs (both.tune - 60.0) < 0.01 && std::abs (now.tune - 30.0) < 0.01);
        CHECK (std::abs (snapOnly.depth1 - 20.0) < 0.01 && std::abs (snapOnly.offset1 - 5.0) < 0.01 && std::abs (snapOnly.depth2 - 80.0) < 0.01);
        CHECK (std::abs (now.depth1 - 80.0) < 0.01 && std::abs (now.offset1 - 20.0) < 0.01);
        CHECK (! snapOnly.oldLeft && ! both.oldLeft && ! now.oldLeft);
        // (snap alone: its link now Tune noise's, over a quarter; Follow's gone. Both held: Tune noise's own kept, the snap's dropped)
        CHECK (snapOnly.links.size() == 1 && snapOnly.links[0].id == "noiseTune" && snapOnly.links[0].macro == 0
               && std::abs (snapOnly.links[0].from) < 1.0e-4f && std::abs (snapOnly.links[0].to - 0.25f) < 1.0e-4f);
        CHECK (both.links.size() == 1 && both.links[0].id == "noiseTune" && both.links[0].macro == 2 && std::abs (both.links[0].to - 0.6f) < 1.0e-4f);
    }
    const int second = static_cast<int> (rate) / block;
    const auto at = [&] (double s) { return static_cast<std::size_t> (s * rate); };
    {
        // Nothing loaded: nothing, no crash; then the sample comes while the press still holds.
        GssAudioProcessor p;
        p.setNonRealtime (true);
        prepare (p, rate);
        p.auditionStart (60);
        Player none { p, {}, {} };
        none.run (40);
        CHECK (none.peak() == 0.0f && none.finite());
        p.loadSampleForTests (testSample (rate), rate, "audition");
        CHECK (waitForBuilds (p, 1));
        Player late { p, {}, {} };
        late.run (second);
        p.auditionStop();
        late.run (3 * second);
        const double held = late.rmsDb (at (0.3), at (0.9)), after = late.rmsDb (at (2.6), at (3.9));
        std::printf ("  audition pressed before the sample was ready: %.1f dB once it is, %.1f dB after the release\n", held, after);
        CHECK (held > -40.0 && after < -90.0);
    }
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "audition");
    CHECK (waitForBuilds (p, 1));
    {
        Player play { p, {}, {} };
        play.run (second / 4);  // silence first
        p.auditionStart (60);
        play.run (second);
        p.auditionStart (64);  // another press: moves to it (no stuck note)
        play.run (second);
        p.auditionStop();
        play.run (3 * second);  // the release (0.5 s), then silence
        const double before = play.rmsDb (0, at (0.24)), first = play.rmsDb (at (0.5), at (1.2)), moved = play.rmsDb (at (1.5), at (2.2)),
                     after = play.rmsDb (at (3.6), at (5.2));
        const double hzFirst = play.dominantHz (at (0.4), at (1.2), rate), hzMoved = play.dominantHz (at (1.4), at (2.2), rate);
        std::printf ("  audition: before %.1f dB, held %.1f dB (%.0f Hz), moved %.1f dB (%.0f Hz), after release %.1f dB\n", before, first, hzFirst, moved,
                     hzMoved, after);
        CHECK (before < -120.0 && first > -40.0 && moved > -40.0 && after < -90.0 && std::abs (hzMoved / hzFirst - 1.0) > 0.03 && play.finite());
    }
    {
        // Many presses with no block between, then a release: nothing left sounding.
        p.reset();
        for (int i = 0; i < 40; ++i)
            p.auditionStart (55 + i % 12);
        p.auditionStop();
        Player burst { p, {}, {} };
        burst.run (3 * second);
        const double after = burst.rmsDb (at (1.5), at (2.9));
        std::printf ("  audition: 40 presses and a release between two blocks: %.1f dB after\n", after);
        CHECK (after < -90.0);
    }
    {
        // A key held on the keyboard and the same note auditioned: the audition's release leaves it.
        p.reset();
        Player keys { p, {}, {} };
        keys.run (second / 4, { { 0, on (60) } });
        p.auditionStart (60);
        keys.run (second / 2);
        p.auditionStop();
        keys.run (2 * second);
        keys.run (2 * second, { { 0, off (60) } });
        const double stillHeld = keys.rmsDb (at (1.5), at (2.5)), released = keys.rmsDb (at (4.0), at (4.7));
        std::printf ("  a key held while the same note is auditioned: %.1f dB after the audition's release, %.1f dB after the key's\n", stillHeld, released);
        CHECK (stillHeld > -40.0 && released < -90.0);
    }
}

// How loud the output gets from a loud sample (a mastered-like mix: peaks at 0 dBFS, about
// -9 dBFS RMS), with the limiter off and on, at the default settings and the densest ones
// (2026-11-05, the user's question: does a loud sample send the output into the red?).
juce::AudioBuffer<float> loudMaster (double rate, double seconds)
{
    const int n = static_cast<int> (seconds * rate);
    juce::AudioBuffer<float> loud (2, n);
    juce::Random noise (0x10ad);
    const double pi = juce::MathConstants<double>::pi;
    double peak = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const double t = i / rate;
        double v = 0.0;
        for (const double f : { 130.81, 164.81, 196.0, 261.63 })
            for (int h = 1; h <= 20; ++h)
                v += std::sin (2.0 * pi * f * h * t + h) / h * 0.18;
        const double beat = std::fmod (t, 0.5);
        v += 1.2 * std::exp (-beat * 18.0) * std::sin (2.0 * pi * (55.0 + 90.0 * std::exp (-beat * 40.0)) * beat);  // a kick every 0.5 s
        for (int c = 0; c < 2; ++c)
        {
            const double s = std::tanh (2.5 * (v + 0.25 * (noise.nextDouble() - 0.5)));  // driven, as a loud master
            loud.setSample (c, i, static_cast<float> (s));
            peak = std::max (peak, std::abs (s));
        }
    }
    loud.applyGain (static_cast<float> (0.999 / peak));
    return loud;
}

void testLoudOutput()
{
    const double rate = 48000.0;
    const juce::AudioBuffer<float> loud = loudMaster (rate, 6.0);
    const int n = loud.getNumSamples();
    double sum = 0.0;
    for (int i = 0; i < n; ++i)
        sum += static_cast<double> (loud.getSample (0, i)) * loud.getSample (0, i);
    std::printf ("  loud: the sample peaks at 0.0 dBFS, %.1f dBFS RMS\n", 10.0 * std::log10 (sum / n));
    const float ceiling = juce::Decibels::decibelsToGain (GssAudioProcessor::limiterCeilingDb);
    int overCeiling = 0;

    struct Case
    {
        const char* name;
        float shape, density, length, spray, mixB;
        int note;
    };
    const Case cases[] { { "default", 0.3f, 2.0f, 1.0f, 0.15f, 0.0f, 60 },
                         { "vertical, densest", 0.0f, 8.0f, 1.0f, 0.15f, 0.0f, 60 },
                         { "horizontal, longest, densest", 1.0f, 8.0f, 4.0f, 0.15f, 0.0f, 60 },
                         { "spray widest, densest", 0.5f, 8.0f, 2.0f, static_cast<float> (gss::Instrument::maxSpraySec), 0.0f, 60 },
                         { "A + B (the same), densest", 0.3f, 8.0f, 1.0f, 0.15f, 50.0f, 60 },
                         { "an octave up, densest", 0.3f, 8.0f, 1.0f, 0.15f, 0.0f, 72 } };
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    p.loadSampleForTests (loud, rate, "loud");
    CHECK (waitForBuilds (p, 1));
    p.loadSampleForTests (loud, rate, "loud B", GssAudioProcessor::slotB);
    CHECK (waitForBuilds (p, 2));
    const int second = static_cast<int> (rate) / block;
    float worstLimited = 0.0f;
    for (const auto& c : cases)
    {
        setParameter (p, "shape", c.shape);
        setParameter (p, "density", c.density);
        setParameter (p, "grainLength", c.length);
        setParameter (p, "spray", c.spray);
        setParameter (p, "mixB", c.mixB);
        double peakDb[2] {}, rmsDb[2] {}, clipped = 0.0;
        for (int limited = 0; limited < 2; ++limited)
        {
            setParameter (p, "limiter", static_cast<float> (limited));
            Player play { p, {}, {} };
            play.run (3 * second, { { 0, on (c.note) } });
            float top = 0.0f;
            int atFull = 0;  // (samples at the ceiling or over)
            const auto from = static_cast<std::size_t> (0.3 * rate);
            for (std::size_t i = from; i < play.left.size(); ++i)
            {
                top = std::max ({ top, std::abs (play.left[i]), std::abs (play.right[i]) });
                atFull += (std::abs (play.left[i]) > ceiling + 1.0e-6f ? 1 : 0) + (std::abs (play.right[i]) > ceiling + 1.0e-6f ? 1 : 0);
            }
            if (limited == 1)
            {
                clipped = 100.0 * atFull / (2.0 * static_cast<double> (play.left.size() - from));
                overCeiling += atFull;
            }
            peakDb[limited] = juce::Decibels::gainToDecibels (static_cast<double> (top), -120.0);
            rmsDb[limited] = play.rmsDb (static_cast<std::size_t> (0.3 * rate), play.left.size());
            if (limited == 1)
                worstLimited = std::max (worstLimited, top);
            play.run (2 * second, { { 0, off (c.note) } });
        }
        std::printf ("  loud, %-30s limiter off: peak %+5.1f dBFS, RMS %5.1f dBFS; on: peak %+5.1f dBFS, RMS %5.1f dBFS, %.2f %% of samples over -1 dBFS\n", c.name,
                     peakDb[0], rmsDb[0], peakDb[1], rmsDb[1], clipped);
    }
    CHECK (worstLimited <= ceiling + 1.0e-6f && overCeiling == 0);  // (the limiter on: never over -1 dBFS)
}

// The output stage (PRODUCT_SPEC §18.6): the latency reported holds the limiter's look-ahead; Auto
// level brings a loud sample and a quiet one to about -18 dBFS (a quiet one 12 dB up at most); new
// projects have it on, projects from before it open with it off.
void testOutputStage()
{
    {
        GssAudioProcessor p;
        prepare (p, 48000.0);
        CHECK (p.getLatencySamples() == 256 + 72);  // 1.5 ms ahead at 48 kHz
        setParameter (p, "lowLatency", 1.0f);
        prepare (p, 48000.0);
        CHECK (p.getLatencySamples() == 64 + 24);  // 0.5 ms
        setParameter (p, "lowLatency", 0.0f);
        prepare (p, 44100.0);
        CHECK (p.getLatencySamples() == 256 + 66);
        std::printf ("  latency: 328 samples at 48 kHz (engine 256, limiter 72), 88 with low latency, 322 at 44.1 kHz\n");
    }
    CHECK (std::abs (juce::Decibels::gainToDecibels (GssAudioProcessor::levelAlignGain (-4.2)) + 13.8f) < 0.01f);
    CHECK (std::abs (juce::Decibels::gainToDecibels (GssAudioProcessor::levelAlignGain (-50.0)) - 12.0f) < 0.01f);  // 12 dB up at most
    CHECK (std::abs (juce::Decibels::gainToDecibels (GssAudioProcessor::levelAlignGain (40.0)) + 36.0f) < 0.01f);   // 36 dB down at most
    CHECK (GssAudioProcessor::levelAlignGain (-200.0) == 1.0f);  // silence: left alone
    {
        GssAudioProcessor fresh;
        CHECK (fresh.getState().getRawParameterValue ("loudnessAlign")->load() == 1.0f);  // new projects: on
        juce::MemoryBlock saved;
        fresh.getStateInformation (saved);
        GssAudioProcessor again;
        again.setStateInformation (saved.getData(), static_cast<int> (saved.getSize()));
        CHECK (again.getState().getRawParameterValue ("loudnessAlign")->load() == 1.0f);  // saved on: stays on
        auto xml = fresh.getState().copyState().createXml();
        juce::XmlElement* param = nullptr;
        for (auto* e : xml->getChildIterator())
            if (e->getStringAttribute ("id") == "loudnessAlign")
                param = e;
        CHECK (param != nullptr);
        xml->removeChildElement (param, true);  // as a project saved before Auto level
        juce::MemoryBlock old;
        juce::AudioProcessor::copyXmlToBinary (*xml, old);
        GssAudioProcessor reopened;
        reopened.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
        CHECK (reopened.getState().getRawParameterValue ("loudnessAlign")->load() == 0.0f);  // keeps its level
        // A preset from before Auto level: the same.
        const juce::File preset = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_old_preset_test.gsspreset");
        preset.replaceWithData (old.getData(), old.getSize());
        GssAudioProcessor withPreset;
        juce::String error;
        CHECK (withPreset.loadPreset (preset, error) && withPreset.getState().getRawParameterValue ("loudnessAlign")->load() == 0.0f);
        preset.deleteFile();
    }
    const double rate = 48000.0;
    const int second = static_cast<int> (rate) / block;
    const juce::AudioBuffer<float> loud = loudMaster (rate, 6.0);
    juce::AudioBuffer<float> quiet (loud);
    quiet.applyGain (juce::Decibels::decibelsToGain (-36.0f));
    const float ceiling = juce::Decibels::decibelsToGain (GssAudioProcessor::limiterCeilingDb);
    for (const bool isLoud : { true, false })
    {
        double rms[2] {}, peak[2] {};
        for (int aligned = 0; aligned < 2; ++aligned)
        {
            GssAudioProcessor p;
            p.setNonRealtime (true);
            prepare (p, rate);
            setParameter (p, "loudnessAlign", static_cast<float> (aligned));
            p.loadSampleForTests (isLoud ? loud : quiet, rate, "level");
            CHECK (waitForBuilds (p, 1));
            Player play { p, {}, {} };
            play.run (4 * second, { { 0, on (60) } });
            const auto from = static_cast<std::size_t> (0.5 * rate);
            rms[aligned] = play.rmsDb (from, play.left.size());
            float top = 0.0f;
            for (std::size_t i = from; i < play.left.size(); ++i)
                top = std::max ({ top, std::abs (play.left[i]), std::abs (play.right[i]) });
            peak[aligned] = juce::Decibels::gainToDecibels (static_cast<double> (top), -120.0);
            CHECK (top <= ceiling + 1.0e-6f);
        }
        std::printf ("  auto level, %s sample: off %5.1f dBFS RMS (peak %+5.1f), on %5.1f dBFS RMS (peak %+5.1f)\n", isLoud ? "loud " : "quiet", rms[0], peak[0],
                     rms[1], peak[1]);
        if (isLoud)
            CHECK (std::abs (rms[1] - GssAudioProcessor::levelTargetDb) < 3.0 && rms[1] < rms[0] - 6.0);
        else
            CHECK (std::abs ((rms[1] - rms[0]) - 12.0) < 0.5);  // 12 dB up, no more
    }
    // A bounce with a note at its very start: at the aligned level from the note's first sample, not
    // eased in from 1 (the limiter off, so only the alignment differs).
    {
        const float* ch[2] = { loud.getReadPointer (0), loud.getReadPointer (1) };
        const double wantDb = juce::Decibels::gainToDecibels (GssAudioProcessor::levelAlignGain (gss::soundingRmsDb (ch, 2, loud.getNumSamples(), static_cast<int> (rate))));
        double first[2] {};
        for (int aligned = 0; aligned < 2; ++aligned)
        {
            GssAudioProcessor p;
            p.setNonRealtime (true);
            prepare (p, rate);
            setParameter (p, "limiter", 0.0f);
            setParameter (p, "loudnessAlign", static_cast<float> (aligned));
            p.loadSampleForTests (loud, rate, "level");
            Player play { p, {}, {} };
            play.run (second / 2, { { 0, on (60) } });  // (offline: the first block waits for the sample)
            first[aligned] = play.rmsDb (0, static_cast<std::size_t> (0.06 * rate));  // the note's first 60 ms
        }
        std::printf ("  auto level from the first sample: %+.2f dB over the first 60 ms (the alignment gain %+.2f dB)\n", first[1] - first[0], wantDb);
        CHECK (std::abs ((first[1] - first[0]) - wantDb) < 0.3);
    }
}

// The view's colour follows Snap as it acts (the user's, 2026-11-05): with its modulation while
// playing, the knob alone before and once the host stops.
void testShownSnap()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "test tones");
    CHECK (waitForBuilds (p, 1));
    setParameter (p, "snap", 100.0f);
    const float before = p.getShownSnap();
    setParameter (p, "macro1", 100.0f);
    setParameter (p, "mod1Source", static_cast<float> (gssmod::Source::macro1));
    setParameter (p, "mod1Target", static_cast<float> (gssmod::snap));
    setParameter (p, "mod1Depth", -60.0f);
    Player play { p, {}, {} };
    play.run (8, { { 0, on (69) } });
    const float modulated = p.getShownSnap();
    setParameter (p, "mod1Depth", 0.0f);
    play.run (2);
    const float unmodulated = p.getShownSnap();
    setParameter (p, "mod1Depth", -60.0f);
    play.run (2);
    p.releaseResources();
    const float stopped = p.getShownSnap();
    // The sample taken out while playing (modulated just before): the knob's again.
    prepare (p, rate);
    play.run (2);
    const float modulatedAgain = p.getShownSnap();
    p.clearSample (GssAudioProcessor::slotA);
    CHECK (waitForBuilds (p, 2));
    play.run (4);
    const float empty = p.getShownSnap();
    CHECK (std::abs (modulatedAgain - 0.4f) < 0.01f);
    CHECK (std::abs (empty - 1.0f) < 1e-6f);
    CHECK (std::abs (before - 1.0f) < 1e-6f);
    CHECK (std::abs (modulated - 0.4f) < 0.01f);
    CHECK (std::abs (unmodulated - 1.0f) < 1e-6f);
    CHECK (std::abs (stopped - 1.0f) < 1e-6f);
    std::printf ("  shown snap: knob %.2f; with macro 1 at -60 %% %.2f; without %.2f; host stopped %.2f; sample taken out %.2f\n",
                 static_cast<double> (before), static_cast<double> (modulated), static_cast<double> (unmodulated), static_cast<double> (stopped),
                 static_cast<double> (empty));
}

// A host's bypass (the VST3 wrapper's own switch: processBlockBypassed in place of processBlock,
// ARCHITECTURE §11.8): a key let go while bypassed does not hang on once the bypass is off, and
// the view's light goes out meanwhile.
void testBypassReleases()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "test tones");
    CHECK (waitForBuilds (p, 1));
    Player play { p, {}, {} };
    const int second = static_cast<int> (rate) / block;
    juce::AudioBuffer<float> buffer (2, block);
    // Twice (the bypass set and taken off again): a key held, bypassed, let go (and another
    // pressed) meanwhile; then the bypass off.
    for (int cycle = 0; cycle < 2; ++cycle)
    {
        play.run (second, { { 0, on (69) } });
        const double held = play.rmsDb (play.left.size() - static_cast<std::size_t> (20 * block), play.left.size());
        float bypassedPeak = 0.0f;
        for (int b = 0; b < second / 2; ++b)
        {
            juce::MidiBuffer midi;
            if (b == 2)
                midi.addEvent (off (69), 10);
            if (b == 4)
                midi.addEvent (on (64), 10);  // (pressed while bypassed: never heard)
            p.processBlockBypassed (buffer, midi);
            bypassedPeak = std::max (bypassedPeak, buffer.getMagnitude (0, block));
        }
        const float lightWhileBypassed = p.getSoundLevel();
        const std::size_t back = play.left.size();
        const auto at = [&] (double s) { return back + static_cast<std::size_t> (s * rate); };
        play.run (3 * second, { { 2 * second + second / 2, off (64) } });
        const double after = play.rmsDb (at (2.0), at (2.5));
        CHECK (held > -40.0);
        CHECK (bypassedPeak == 0.0f);
        CHECK (lightWhileBypassed == 0.0f);
        CHECK (after < -90.0);
        std::printf ("  bypass %d: %.1f dB held; the key let go (and another pressed) while bypassed: %.1f dB 2-2.5 s after; light while bypassed %.4f\n",
                     cycle + 1, held, after, static_cast<double> (lightWhileBypassed));
    }
    // And after it, keys play as before.
    const std::size_t from = play.left.size();
    play.run (second, { { 0, on (69) } });
    const double again = play.rmsDb (from + static_cast<std::size_t> (second / 2 * block), play.left.size());
    CHECK (again > -40.0);
    std::printf ("  bypass: a key after it %.1f dB\n", again);
}

// The on/off parameters hold exactly 0 or 1, and every parameter reads back after a state load
// what it read when the state was taken, as pluginval's "Plugin state restoration" checks it
// (ARCHITECTURE §11.8: with JUCE's bool parameter a switch set to 0.3 read back 0.3, or the
// value set since, though it was off throughout).
// The picture's quality on slower GPUs (QualityGovernor, ARCHITECTURE §11.12): steady and fast
// frames stay at full quality; frames running long step down a level a second, to the lightest
// and no further; calm brings it back up only after five calm seconds, a level at a time; by
// intervals a lone stall a second changes nothing, frames late throughout do; the first two
// seconds are not judged; a fixed level stays.
void testPictureQuality()
{
    using gssvis::QualityGovernor;
    const float due = 1000.0f / 60.0f;
    // Feeds `seconds` of frames at 60 a second from `t`, each `ms` (or a stall of `stallMs` once a
    // second); returns the level after it and the most it reached.
    const auto feed = [due] (QualityGovernor& g, double& t, double seconds, float ms, bool byInterval, float stallMs = 0.0f) {
        int most = g.level();
        const int frames = static_cast<int> (seconds * 60.0);
        for (int i = 0; i < frames; ++i)
        {
            t += 1.0 / 60.0;
            const float x = stallMs > 0.0f && i % 60 == 30 ? stallMs : ms;
            most = std::max (most, g.frame (t, x, due, byInterval));
        }
        return std::pair<int, int> { g.level(), most };
    };
    {
        QualityGovernor g;
        double t = 100.0;
        const auto fast = feed (g, t, 10.0, 0.4f, false);
        CHECK (fast.first == 0 && fast.second == 0);
        // Long frames (12 ms of GPU, over half of 16.7): a level a second down to 3, no further.
        const auto slow = feed (g, t, 1.05, 12.0f, false);
        CHECK (slow.first == 1);
        const auto slower = feed (g, t, 5.0, 12.0f, false);
        CHECK (slower.first == QualityGovernor::lightest && slower.second == QualityGovernor::lightest);
        // Calm (1 ms): one level up only after five calm seconds, the next five seconds later.
        const auto calm4 = feed (g, t, 4.0, 1.0f, false);
        CHECK (calm4.first == 3);
        const auto untilChange = [&] (double most) {
            const double from = t;
            const int was = g.level();
            while (g.level() == was && t - from < most)
                feed (g, t, 1.0 / 60.0, 1.0f, false);
            return t - from;
        };
        const double first = 4.0 + untilChange (5.0);
        CHECK (g.level() == 2 && first >= 5.0 && first <= 6.3);
        const double next = untilChange (8.0);
        CHECK (g.level() == 1 && next >= 5.0 && next <= 6.3);
        // In between (5 ms: neither long nor calm): it stays.
        const auto middle = feed (g, t, 20.0, 5.0f, false);
        CHECK (middle.first == 1);
        std::printf ("  picture quality by GPU time: fast 0, long frames down to %d; calm: up after %.2f s, again after %.2f s; in between it stays at %d\n",
                     slower.first, first, next, middle.first);
    }
    {
        // By intervals: 60 a second with a 120 ms stall once a second: nothing; at 30 a second
        // throughout (33 ms intervals): down.
        QualityGovernor g;
        double t = 0.0;
        const auto stalls = feed (g, t, 10.0, due, true, 120.0f);
        CHECK (stalls.second == 0);
        const auto late = feed (g, t, 2.1, 33.3f, true);  // (the window it begins in is mostly the stalls' phase)
        CHECK (late.first == 1);
        std::printf ("  picture quality by intervals: a stall a second changes nothing, frames at half rate step down\n");
    }
    {
        // The first two seconds are not judged; a fixed level stays whatever comes.
        QualityGovernor g;
        double t = 0.0;
        const auto early = feed (g, t, 1.9, 30.0f, false);
        CHECK (early.second == 0);
        QualityGovernor fixed;
        fixed.force (2);
        double u = 0.0;
        const auto f1 = feed (fixed, u, 5.0, 0.1f, false);
        const auto f2 = feed (fixed, u, 5.0, 30.0f, false);
        CHECK (f1.first == 2 && f1.second == 2 && f2.first == 2 && f2.second == 2);
        fixed.force (9);
        CHECK (fixed.level() == QualityGovernor::lightest);
    }
    {
        // A step up taken back within 30 s: the next one needs twice the calm (no see-sawing).
        QualityGovernor g;
        double t = 0.0;
        feed (g, t, 4.2, 12.0f, false);
        const int low = g.level();
        const auto calmUntilUp = [&] (double most) {
            double calmFor = 0.0;
            while (g.level() == low && calmFor < most)
            {
                feed (g, t, 1.0 / 60.0, 1.0f, false);
                calmFor += 1.0 / 60.0;
            }
            return calmFor;
        };
        const double firstUp = calmUntilUp (20.0);
        CHECK (low >= 1 && g.level() == low - 1 && firstUp <= 6.3);
        feed (g, t, 2.1, 12.0f, false);  // too much again: back down
        CHECK (g.level() == low);
        const double secondUp = calmUntilUp (30.0);
        CHECK (g.level() == low - 1 && secondUp >= 10.0 && secondUp <= 11.3);
        std::printf ("  picture quality: a step up taken back, the next after %.2f s of calm (the first after %.2f s)\n", secondUp, firstUp);
    }
}

// The GPU view's moving part (LiveLight, ARCHITECTURE §11.12) at each frame's own time: nothing
// while the scene is not live; empty windows lit by nothing; the glint following the mouse in
// time (still or away it stays); with a note, a beam per layer and the grains' footprints, the
// window lit; drawn again at the same time the same (it only assigns: nothing piles up); the
// playheads read from the processor each frame, so the beams move between the message
// thread's scenes.
void testLiveLight()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "test tones");
    CHECK (waitForBuilds (p, 1));
    LiveLight live { p };
    gssvis::Scene scene;
    gssvis::Scene::Beam marker;
    marker.x = 123.0f;
    scene.window[0].beams.push_back (marker);
    live.fill (scene, 10.0);  // (not live: left alone)
    CHECK (scene.window[0].beams.size() == 1 && scene.window[0].beams[0].x == 123.0f);
    scene.live = true;
    scene.windows = 2;
    scene.window[1].thin = true;
    scene.mouse = { 900.0f, 0.0f };
    scene.mouseIn = true;
    for (int i = 0; i < 60; ++i)
        live.fill (scene, 10.0 + i / 60.0);
    CHECK (scene.window[0].beams.empty() && scene.window[0].footprints.empty() && live.light (0) == 0.0f);  // (no sample shown)
    const float followed = scene.bandX;
    CHECK (std::abs (followed - 900.0f) < 5.0f);
    scene.mouseIn = false;
    scene.mouse = { 100.0f, 0.0f };
    for (int i = 0; i < 30; ++i)
        live.fill (scene, 11.0 + i / 60.0);
    CHECK (scene.bandX == followed);  // (away: it stays)

    // A note: the window with the sample, the playheads and particles as the processor has them.
    auto& w = scene.window[0];
    w.overview = p.getOverview();
    w.slab = { 20.0f, 40.0f, 900.0f, 320.0f };
    w.plot = { 30.0f, 50.0f, 880.0f, 300.0f };
    Player play { p, {}, {} };
    const int second = static_cast<int> (rate) / block;
    play.run (second / 2, { { 0, on (69) } });
    double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    for (int i = 0; i < 30; ++i)
    {
        play.run (2);
        now = juce::Time::getMillisecondCounterHiRes() * 0.001;
        live.fill (scene, now);
    }
    const std::size_t beams = w.beams.size(), footprints = w.footprints.size();
    const float lit = live.light (0);
    std::printf ("  live light: %zu beams, %zu footprints, the window's light %.3f\n", beams, footprints, static_cast<double> (lit));
    CHECK (beams == 6 && footprints > 0 && lit > 0.0f);
    // Drawn again at the same time: the same (nothing piles up, the light does not move on).
    const float x0 = w.beams[0].x;
    live.fill (scene, now);
    CHECK (w.beams.size() == beams && w.footprints.size() == footprints && w.beams[0].x == x0 && live.light (0) == lit);
    // A moment later, with no new scene: the beams moved on (the playheads read at the frame).
    play.run (second / 4);
    live.fill (scene, juce::Time::getMillisecondCounterHiRes() * 0.001);
    CHECK (w.beams.size() == beams && w.beams[0].x != x0);
}

void testSwitchParameters()
{
    GssAudioProcessor p;
    juce::Random random (0x51c4);
    int switches = 0;
    for (auto* parameter : p.getParameters())
        if (parameter->isBoolean())
        {
            ++switches;
            const float before = parameter->getDefaultValue();
            CHECK (before == 0.0f || before == 1.0f);
            parameter->setValue (0.3f);
            CHECK (parameter->getValue() == 0.0f);
            parameter->setValue (0.7f);
            CHECK (parameter->getValue() == 1.0f);
            CHECK (parameter->getText (0.3f, 16) == "Off" && parameter->getText (0.7f, 16) == "On");
            CHECK (parameter->getValueForText ("On") == 1.0f && parameter->getValueForText ("off") == 0.0f);
            CHECK (parameter->getNumSteps() == 2 && parameter->isDiscrete());
            parameter->setValue (before);
        }
    CHECK (switches == 244);  // (244 since 2026-11-28: the four LFOs' Drunk; 240 since 2026-11-25: Snap to chord; 239 since 2026-11-23: Position on hits; 238 since 2026-11-21: Loop; 44 since stage 5a: the attacks' own place; 53 since 5d: each cloud's Doppler; 104 since 2026-11-09: each cloud's
                              // five effects, the six objects, switched; 141: each cloud's four glitches and the attacks'; 237 since 2026-11-10: layers 9-16 their own twelve)
    {
        // (JUCE's text reading: other words and numbers; the state tree reads the switch as 0 or 1)
        auto* limiter = p.getState().getParameter ("limiter");
        CHECK (dynamic_cast<SwitchParameter*> (limiter) != nullptr && limiter->getVersionHint() == 1);
        CHECK (limiter->getValueForText ("yes") == 1.0f && limiter->getValueForText ("0") == 0.0f && limiter->getValueForText ("7") == 1.0f);
        limiter->setValueNotifyingHost (0.3f);
        CHECK (p.getState().getRawParameterValue ("limiter")->load() == 0.0f && limiter->getValue() == 0.0f);
        limiter->setValueNotifyingHost (0.6f);
        CHECK (p.getState().getRawParameterValue ("limiter")->load() == 1.0f);
    }

    // pluginval's order: random values everywhere; the state; then each parameter in turn set to
    // another random value and the state put back.
    // (set as the VST3 wrapper sets them: the listeners told, so the state tree follows)
    for (auto* parameter : p.getParameters())
        parameter->setValueNotifyingHost (random.nextFloat());
    juce::MemoryBlock saved;
    p.getStateInformation (saved);
    int notRestored = 0;
    for (auto* parameter : p.getParameters())
    {
        const float original = parameter->getValue();
        parameter->setValueNotifyingHost (random.nextFloat());
        p.setStateInformation (saved.getData(), static_cast<int> (saved.getSize()));
        if (std::abs (parameter->getValue() - original) > 0.1f)
        {
            ++notRestored;
            std::printf ("  not restored: %s, %.3f after %.3f\n", parameter->getName (64).toRawUTF8(), parameter->getValue(), original);
        }
    }
    CHECK (notRestored == 0);
    juce::MemoryBlock again;
    p.getStateInformation (again);
    CHECK (again == saved);
    std::printf ("  switches: %d on/off parameters hold 0 or 1; %d parameters restored as they read\n", switches, p.getParameters().size());
}

// Stage 4's layout numbers (the approved mockup's): the sections' heights open and folded, the
// windows taking what they leave, A and B within theirs; the editor's folds saved with the
// project, not with presets.
void testLayout()
{
    using namespace gsslayout;
    const auto main = pageSections (0, 0);
    // (2026-11-26: HARMONY under the main row; open with each grain, the layers folded, as much as
    // leaves the tracks their strips: harmony and the layers together leave them none, keepTracksRoom)
    // (2026-11-30: VOICE, from the VOICE page, a fold after harmony)
    const std::vector<float> open { 1.0f, 1.0f, 0.0f, 0.0f, 1.0f }, suggested { 1.0f, 0.0f, 0.0f, 0.0f, 0.0f };
    const float allOpen = stackHeight (main, open), folded = stackHeight (main, suggested);
    const auto tops = sectionTops (main, suggested);
    const float empty = windowsHeight (folded);
    std::printf ("  layout: main page %.0f px open, %.0f folded (the tracks %.0f px)\n", allOpen, folded, empty);
    // (2026-11-25: MAIN's macros' row gone to the bar under every page)
    CHECK (std::abs (allOpen - 490.0f) < 0.01f && std::abs (folded - 310.0f) < 0.01f && std::abs (tops[0] - (height - bottomMargin - folded)) < 0.01f
           && ease (0.0f) == 0.0f && ease (1.0f) == 1.0f && std::abs (ease (0.5f) - 0.5f) < 1e-6f);

    // 2026-11-13 (docs/art/main_compact.html): 680 high; the tracks at the top.
    // (2026-11-25: the pages 680 high, the macros' bar 60 under them: the window 740)
    CHECK (height == 680.0f && GssAudioProcessorEditor::baseHeight == 740 && GssAudioProcessorEditor::baseWidth == 1200 && macroBarTop == 680.0f && macroBarHeight == 60.0f);
    CHECK (std::abs (windowsHeight (allOpen) - 98.0f) < 0.01f && std::abs (windowsHeight (490.0f) - 98.0f) < 0.01f && std::abs (empty - 278.0f) < 0.01f && windowsHeight (5000.0f) == 0.0f);
    CHECK (windowsHeight (stackHeight (main, { 1.0f, 1.0f, 0.0f, 1.0f, 0.0f })) < 2.0f * trackStrip + trackGap);  // (harmony and the layers: no room)
    CHECK (windowsHeight (stackHeight (main, { 1.0f, 0.0f, 0.0f, 1.0f, 0.0f })) >= 2.0f * trackStrip + trackGap);  // (2026-11-30: the layers alone: room for the strips)
    const auto near = [] (juce::Rectangle<float> r, float x, float y, float w, float h) {
        return std::abs (r.getX() - x) < 0.01f && std::abs (r.getY() - y) < 0.01f && std::abs (r.getWidth() - w) < 0.01f && std::abs (r.getHeight() - h) < 0.01f;
    };
    // (everything open: the two strips and nothing else, as the sample has them)
    const auto tight = tracks (windowsTop, 90.0f, 0.0f);
    CHECK (near (tight.a, 86.0f, 56.0f, 834.0f, 41.0f) && near (tight.b, 86.0f, 105.0f, 834.0f, 41.0f) && tight.spectrum.isEmpty());
    CHECK (near (tight.mix, 24.0f, 56.0f, 54.0f, 90.0f) && near (tight.match, 1112.0f, 56.0f, 64.0f, 90.0f));
    CHECK (near (tight.gainA, 932.0f, 56.0f, 176.0f, 41.0f) && near (tight.gainB, 932.0f, 105.0f, 176.0f, 41.0f));
    // (the rule: 120 px under the two strips, or no spectrum; then the strips share what there is, 86 at most)
    CHECK (! spectrumFits (90.0f) && ! spectrumFits (180.0f) && ! spectrumFits (217.0f) && spectrumFits (218.0f) && spectrumFits (358.0f));
    const auto layersOpen = tracks (windowsTop, 180.0f, 0.0f), tall = tracks (windowsTop, 358.0f, 0.0f);
    CHECK (near (layersOpen.a, 86.0f, 56.0f, 834.0f, 86.0f) && near (layersOpen.b, 86.0f, 150.0f, 834.0f, 86.0f) && layersOpen.spectrum.isEmpty());
    CHECK (std::abs (tall.a.getHeight() - 86.0f) < 0.01f && tall.spectrum.isEmpty());
    // (with the spectrum in: strips of 41, the spectrum under them down to the area's end)
    const auto roomy = tracks (windowsTop, 358.0f, 1.0f);
    CHECK (near (roomy.a, 86.0f, 56.0f, 834.0f, 41.0f) && near (roomy.b, 86.0f, 105.0f, 834.0f, 41.0f) && near (roomy.spectrum, 24.0f, 154.0f, 1152.0f, 260.0f));
    CHECK (near (roomy.mix, 24.0f, 56.0f, 54.0f, 90.0f));
    // (coming in: between the two, nothing past the area's end)
    const auto half = tracks (windowsTop, 358.0f, 0.5f);
    CHECK (half.a.getHeight() > 41.0f && half.a.getHeight() < 86.0f && std::abs (half.spectrum.getBottom() - (windowsTop + 358.0f)) < 0.01f
           && half.spectrum.getY() > half.b.getBottom() && half.spectrum.getHeight() > 0.0f);
    // (no room at all: nothing negative)
    const auto none = tracks (windowsTop, 0.0f, 0.0f);
    CHECK (none.a.getHeight() == 0.0f && none.b.getHeight() == 0.0f && none.spectrum.isEmpty());

    GssAudioProcessor p;
    CHECK (p.getEditorFolds() == -1);
    p.setEditorFolds (0x2d);
    juce::MemoryBlock saved;
    p.getStateInformation (saved);
    GssAudioProcessor restored;
    restored.setStateInformation (saved.getData(), static_cast<int> (saved.getSize()));
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_layout_preset");
    folder.deleteRecursively();
    folder.createDirectory();
    const auto preset = folder.getChildFile ("folds.gsspreset");
    juce::String error;
    const bool savedPreset = p.savePreset (preset, false, error);
    juce::MemoryBlock data;
    preset.loadFileAsData (data);
    const auto* bytes = static_cast<const char*> (data.getData());
    const bool inPreset = std::string (bytes, bytes + data.getSize()).find ("editorFolds") != std::string::npos;
    std::printf ("  editor folds: restored %d (saved 45); preset saved %s, folds in it: %s\n", restored.getEditorFolds(), savedPreset ? "yes" : "NO",
                 inPreset ? "YES" : "no");
    CHECK (restored.getEditorFolds() == 0x2d && savedPreset && ! inPreset && data.getSize() > 100);
    folder.deleteRecursively();
}

// (2026-11-09, user) Back on MAIN from SPACE or FX: A's title row (its sample key, how it aligns)
// shown again; it was hidden for the room and stayed hidden until the editor was opened again.
// (2026-11-13: the title row is the spectrum's, under the tracks' strips: shown where the
// spectrum is. MOD as a new project has it leaves the spectrum no room: the strips alone.)
void testTitleRowAfterSpace()
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    prepare (p, rate);
    p.loadSampleForTests (testSample (rate), rate, "partials");
    CHECK (waitForBuilds (p, 1));
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto* e = dynamic_cast<GssAudioProcessorEditor*> (editor.get());
    if (e == nullptr)
        return;
    std::vector<juce::Component*> all;
    const std::function<void (juce::Component&)> collect = [&] (juce::Component& c) {
        for (auto* child : c.getChildren())
        {
            all.push_back (child);
            collect (*child);
        }
    };
    collect (*e);
    const auto byTip = [&all] (const char* start) -> juce::Component* {
        for (auto* c : all)
            if (auto* t = dynamic_cast<juce::SettableTooltipClient*> (c); t != nullptr && t->getTooltip().startsWith (start))
                return c;
        return nullptr;
    };
    auto* sampleKey = byTip ("The sample's own key");
    auto* align = byTip ("How the sample moves");
    const auto captionShown = [&all] {
        for (auto* c : all)
            if (auto* l = dynamic_cast<juce::Label*> (c); l != nullptr && l->getText() == "Sample key" && l->isVisible())
                return true;
        return false;
    };
    CHECK (sampleKey != nullptr && align != nullptr);
    if (sampleKey == nullptr || align == nullptr)
        return;
    const auto shownOn = [&] (int page) {
        e->showPage (page);
        for (int i = 0; i < 10; ++i)
            e->refreshNow();
        const bool shown = sampleKey->isVisible() && align->isVisible() && captionShown();
        CHECK (shown == (e->spectrumShown() == GssAudioProcessor::slotA));
        return shown;
    };
    const bool first = shownOn (0), onSpace = shownOn (3), backFromSpace = shownOn (0);
    const bool onFx = shownOn (4), voiceFromFx = shownOn (1), modShown = shownOn (2), backFromFx = (shownOn (4), shownOn (0));
    std::printf ("  A's title row (sample key, align): MAIN %s, SPACE %s (hidden for the room), MAIN after SPACE %s, FX %s, VOICE after FX %s, MOD %s, "
                 "MAIN after FX %s\n",
                 first ? "shown" : "HIDDEN", onSpace ? "SHOWN" : "hidden", backFromSpace ? "shown" : "HIDDEN", onFx ? "SHOWN" : "hidden",
                 voiceFromFx ? "shown" : "HIDDEN", modShown ? "shown" : "HIDDEN", backFromFx ? "shown" : "HIDDEN");
    // (2026-11-26: MOD's pitch bend gone to HARMONY: room for the spectrum there too)
    CHECK (first && ! onSpace && backFromSpace && ! onFx && voiceFromFx && modShown && backFromFx);
}

void testResampling()
{
    // An impulse comes out where it belongs at the new rate (no delay added).
    juce::AudioBuffer<float> impulse (2, 44100);
    impulse.clear();
    impulse.setSample (0, 10000, 1.0f);
    impulse.setSample (1, 10000, 1.0f);
    const auto out = GssAudioProcessor::resample (impulse, 44100.0, 48000.0);
    int at = 0;
    for (int i = 0; i < out.getNumSamples(); ++i)
        if (std::abs (out.getSample (0, i)) > std::abs (out.getSample (0, at)))
            at = i;
    std::printf ("  resampling 44.1 -> 48 kHz: an impulse at 10000 comes out at %d (expected %.1f), %d samples long\n", at,
                 10000.0 * 48000.0 / 44100.0, out.getNumSamples());
    CHECK (std::abs (at - 10000.0 * 48000.0 / 44100.0) <= 1.0 && out.getNumSamples() == 48000);
}
} // namespace

int runAutomationBench (int argc, char** argv);  // bench/BenchAutomation.cpp

// Not a test (--play-preset <preset> <folder for the test log> [seconds] [wav to write] [sample]): a
// preset loaded over the test tones (or a sample file) and one note held with a test log going, to
// look at what its modulation does (bench/preset_from_log.py makes such presets). With a wav to
// write: the note let go a second and a half before the end, what was played written to it (never
// over a file that is there). GSS_GRAIN_CEILING in the environment: the grains' work ceiling the
// instruments begin with (0: none; ARCHITECTURE 13.36).
// ---- Color bass presets (2026-11-19, docs/COLOR_BASS_IDEAS.md §6.5) ----
// Whole presets without samples: A a chord / colour pad, B a bass. Modern, 6 layers: the two
// darkest from B (the bass), the four brighter from A (the chords). The macros, the same in all:
// Rate (the LFOs' note values), Position, Bright, Bass / Chords, Pulse (the chords' layers gated by
// LFO 1, the bass not), Shape, Width (the chords' layers only), Wild (glitches in key on the chords).
namespace colorbass
{
juce::RangedAudioParameter& param (GssAudioProcessor& p, const juce::String& id)
{
    auto* q = p.getState().getParameter (id);
    if (q == nullptr)
    {
        std::printf ("color bass presets: no parameter %s\n", id.toRawUTF8());
        std::abort();
    }
    return *q;
}
void set (GssAudioProcessor& p, const juce::String& id, float value)
{
    auto& q = param (p, id);
    q.setValueNotifyingHost (q.convertTo0to1 (value));
}
void choose (GssAudioProcessor& p, const juce::String& id, const juce::String& text)
{
    auto& q = param (p, id);
    const float v = q.getValueForText (text);
    if (q.getText (v, 0) != text)
    {
        std::printf ("color bass presets: %s has no choice '%s'\n", id.toRawUTF8(), text.toRawUTF8());
        std::abort();
    }
    q.setValueNotifyingHost (v);
}
void link (GssAudioProcessor& p, int macro, const juce::String& id, float from, float to)
{
    auto& q = param (p, id);
    if (! p.linkMacro (macro, id, q.convertTo0to1 (from), q.convertTo0to1 (to)))
    {
        std::printf ("color bass presets: macro %d cannot hold %s\n", macro + 1, id.toRawUTF8());
        std::abort();
    }
}
juce::String layer (int k, const char* what)
{
    return "layer" + juce::String (k + 1) + what;
}
constexpr int upperLayers[] { 1, 2, 3, 4, 5 };  // (all but the sub)

// (2026-11-23, the user: wherever Position is, a whole bass, not the loop playing on; Rate there,
// but each hit whole, as a bass is; the chords from the sample and Snap, the prism only a colour;
// nothing made for this preset alone.) A bass loop in A. Position picks a hit (Position on hits),
// Jump on the beat strikes it again every Rate; Snap pulls its partials to the note and key.
void base (GssAudioProcessor& p)
{
    choose (p, "keyRoot", "F");
    choose (p, "keyMode", "Minor");
    choose (p, "layerMode", "Modern");
    set (p, "layers", 6.0f);
    set (p, "mixB", 0.0f);
    // Each note a hit: from its beginning, struck again on the beat.
    set (p, "positionHits", 1.0f);
    set (p, "beatJump", 1.0f);
    set (p, "beatJumpEvery", 6.0f);  // (1 beat)
    set (p, "speed", 1.0f);
    set (p, "loop", 1.0f);
    // Tight grains that keep the hit's attack where it is.
    set (p, "shape", 0.15f);
    set (p, "density", 6.0f);
    set (p, "spray", 0.01f);
    set (p, "transientProtect", 100.0f);
    set (p, "snap", 100.0f);
    set (p, "attack", 0.002f);
    set (p, "release", 0.15f);
    set (p, "velocityDepth", 0.3f);
    // (2026-11-23, the user: a chord track sent to it) The chord input on channel 2: its notes are
    // the chord everything below follows (none sent: the key's triad on the note).
    set (p, "chordChannel", 2.0f);
    set (p, "snapToChord", 1.0f);  // (2026-11-25: the bass's own partials pulled to the chord sent, as Pitchmap)
    set (p, "noiseTune", 80.0f);   // (2026-11-26, the user: "into the preset") its noise and attacks ringing on the chord too
    // The colour: the prism on every layer (2026-11-25: the sub's copies too, the chord's body), the
    // chord track's notes where it plays them, as much as Color says.
    for (int k = 0; k < 6; ++k)
    {
        set (p, layer (k, "PrismOn"), 1.0f);
        choose (p, layer (k, "Prism"), "Chord");
        set (p, layer (k, "PrismWidth"), 25.0f);
        set (p, layer (k, "PrismAmount"), 0.0f);
    }
    for (int k : upperLayers)
    {
        // Grit on the chord, there but at 0 until Grit.
        for (const char* g : { "Crush", "Zip" })
            set (p, layer (k, (juce::String (g) + "On").toRawUTF8()), 1.0f);
        choose (p, layer (k, "CrushMode"), "In chord");
        choose (p, layer (k, "ZipMode"), "In chord");
    }
    // Spread: the layers fanned out left and right and pushed back, into the fog and the strings,
    // both on the chord (on, at 0 until Spread).
    set (p, "fogOn", 1.0f);
    set (p, "fogAmount", 0.0f);
    set (p, "fogInKey", 70.0f);
    choose (p, "fogTuning", "Chord");
    set (p, "stringsOn", 1.0f);
    set (p, "stringsAmount", 0.0f);
    choose (p, "stringsTuning", "Chord");
    // The macros (the user: back the A / B and the Shape; a Spread; Snap left at 100 on MAIN).
    const char* names[] { "Position", "Rate", "Speed", "Shape", "Color", "Grit", "Spread", "A / B" };
    for (int m = 0; m < 8; ++m)
        p.setMacroName (m, names[m]);
    link (p, 0, "position", 0.0f, 100.0f);
    link (p, 1, "beatJumpEvery", 9.0f, 2.0f);  // (4 beats .. 1/16)
    link (p, 2, "speed", 0.0f, 1.5f);
    link (p, 2, "grainLength", 2.0f, 0.7f);  // (slow: long smooth grains; fast: short)
    link (p, 3, "shape", 0.04f, 0.75f);      // (short grains .. long smooth tiles)
    link (p, 3, "density", 8.0f, 3.0f);
    for (int k = 0; k < 6; ++k)
        link (p, 4, layer (k, "PrismAmount"), 0.0f, 100.0f);
    link (p, 5, "fxCrushMaster", 0.0f, 250.0f);
    link (p, 5, "fxZipMaster", 0.0f, 250.0f);
    // (the layers' own places fanned out; Spread scales them all from the middle, ALL LAYERS: a macro
    // holds eight at most)
    const float fan[] { 0.0f, -35.0f, 35.0f, -70.0f, 70.0f, -100.0f };
    for (int k = 0; k < 6; ++k)
    {
        set (p, layer (k, "Pan"), fan[k]);
        set (p, layer (k, "Spread"), k > 0 ? 40.0f : 0.0f);
        link (p, 7, layer (k, "MixB"), 0.0f, 100.0f);
    }
    link (p, 6, "spaceWidth", 0.0f, 130.0f);
    link (p, 6, "spaceSpread", 0.0f, 150.0f);
    link (p, 6, "spaceDepth", 0.0f, 50.0f);
    link (p, 6, "fogAmount", 0.0f, 80.0f);
    link (p, 6, "stringsAmount", 0.0f, 60.0f);
    // Where they stand.
    const float at[] { 0.0f, 43.0f, 67.0f, 15.0f, 50.0f, 0.0f, 0.0f, 0.0f };
    for (int m = 0; m < 8; ++m)
        set (p, "macro" + juce::String (m + 1), at[m]);
}

// What the preset's notes say: how to use it.
const char* const notes =
    "A: a bass loop (B, if you like: another sound, blended in by A / B). Position picks a hit in the loop (the lit mark on the track): "
    "every note starts at that hit's beginning, wherever Position is. Rate strikes it again, every 4 beats to every 1/16, a whole hit each time.\n"
    "Chords: the sample's, pulled to the note and the key by Snap; and a chord track's: send it to this instrument on MIDI channel 2 "
    "(Chord in: Ch 2, HARMONY on MAIN, where the chord coming in lights up): Snap (To chord) pulls the bass's own partials onto its notes, and Tune noise rings its noise and attacks on them. Color adds the chord's notes where the chord track plays them, in the bass's own sound (with no chord sent: a third, "
    "a fifth and an octave in key); "
    "Grit glitches on the chord; Spread fans the layers out and back into the fog and the strings, both on the chord.\n"
    "Speed: how fast the hit plays. Shape: short grains to long, smooth ones. Set in F minor: set the key to your song's.";

struct Preset
{
    const char* name;
    const char* about;
    void (*make) (GssAudioProcessor&);
};

void none (GssAudioProcessor&) {}

const std::vector<Preset>& presets()
{
    static const std::vector<Preset> all {
        // (2026-11-23, the user: "one color bass preset is enough"; the factory's)
        { "Color Bass", "A bass loop: each note a whole hit, struck again on the beat", none },
    };
    return all;
}

// Made on a fresh processor and saved (without samples).
bool make (const Preset& preset, const juce::File& file, juce::String& error)
{
    GssAudioProcessor p;
    prepare (p, 48000.0);
    base (p);
    preset.make (p);
    p.setPresetInfo ({ "Bass", "Color Bass", notes });
    return p.savePreset (file, false, error);
}

// A bass loop: four hits a second apart, each F1's saw with its sub dying away (2026-11-23).
juce::AudioBuffer<float> bassLoop (double rate)
{
    const int n = static_cast<int> (4.0 * rate);
    juce::AudioBuffer<float> audio (2, n);
    audio.clear();
    const double f = 43.65, twoPi = 2.0 * juce::MathConstants<double>::pi;
    for (int hit = 0; hit < 4; ++hit)
        for (int i = 0; i < static_cast<int> (0.6 * rate); ++i)
        {
            const double t = i / rate, env = std::exp (-t / 0.25);
            double x = 0.35 * std::sin (twoPi * f * t);
            for (int h = 2; h <= 30; ++h)
                x += 0.2 / h * std::sin (twoPi * f * h * t);
            const int at = static_cast<int> (hit * rate) + i;
            audio.setSample (0, at, static_cast<float> (x * env));
            audio.setSample (1, at, static_cast<float> (x * env));
        }
    return audio;
}
// The sounds the check plays them with: A a pad in F minor (F, A flat, C; a slow vibrato), B a
// bass on F1 (a saw and its sub, a slow growl).
juce::AudioBuffer<float> chordPad (double rate)
{
    const int n = static_cast<int> (4.0 * rate);
    juce::AudioBuffer<float> audio (2, n);
    const double notes[] { 174.61, 207.65, 261.63 };
    const double twoPi = 2.0 * juce::MathConstants<double>::pi;
    for (int i = 0; i < n; ++i)
    {
        const double t = i / rate, vib = 1.0 + 0.003 * std::sin (twoPi * 5.0 * t);
        double l = 0.0, r = 0.0;
        for (int v = 0; v < 3; ++v)
            for (int h = 1; h <= 12; ++h)
            {
                const double a = 0.05 / h * std::sin (twoPi * notes[v] * h * vib * t + v + 0.3 * h);
                l += a * (v == 0 ? 1.1 : 0.9);
                r += a * (v == 2 ? 1.1 : 0.9);
            }
        audio.setSample (0, i, static_cast<float> (l));
        audio.setSample (1, i, static_cast<float> (r));
    }
    return audio;
}
juce::AudioBuffer<float> bassNote (double rate)
{
    const int n = static_cast<int> (4.0 * rate);
    juce::AudioBuffer<float> audio (2, n);
    const double f = 43.65, twoPi = 2.0 * juce::MathConstants<double>::pi;
    for (int i = 0; i < n; ++i)
    {
        const double t = i / rate, growl = 0.5 + 0.5 * std::sin (twoPi * 1.5 * t);
        double x = 0.35 * std::sin (twoPi * f * t);
        for (int h = 2; h <= 30; ++h)
            x += (0.12 + 0.1 * growl) / h * std::sin (twoPi * f * h * t);
        audio.setSample (0, i, static_cast<float> (x));
        audio.setSample (1, i, static_cast<float> (x));
    }
    return audio;
}
} // namespace colorbass

// `--make-color-bass <folder>`: the color bass presets written there (none written over).
int makeColorBassPresets (int argc, char** argv)
{
    if (argc < 3)
    {
        std::printf ("usage: gss_plugin_tests --make-color-bass <folder>\n");
        return 1;
    }
    const juce::File folder (juce::String::fromUTF8 (argv[2]));
    folder.createDirectory();
    int failed = 0;
    for (const auto& preset : colorbass::presets())
    {
        const auto file = folder.getChildFile (juce::String (preset.name) + GssAudioProcessor::presetExtension);
        juce::String error;
        if (file.exists())
            std::printf ("already there, not written over: %s\n", file.getFullPathName().toRawUTF8());
        else if (colorbass::make (preset, file, error))
            std::printf ("%s: %s\n", file.getFullPathName().toRawUTF8(), preset.about);
        else
        {
            std::printf ("%s not written: %s\n", preset.name, error.toRawUTF8());
            ++failed;
        }
    }
    return failed == 0 ? 0 : 1;
}

// Each color bass preset, made, loaded over a chord pad (A) and a bass (B) and played: it sounds,
// within the limiter, with the bass's low end and the chords' middle; on the first, the macros do
// what they say (Pulse gates, Bright brightens, Bass / Chords moves the balance, Wild glitches).
struct ColorBassBands
{
    double low = -200.0, mid = -200.0, high = -200.0, all = -200.0, peak = -200.0, swing = 0.0;
    double upperSwing = 0.0;  // (the same for 1 .. 3 kHz: what a filter sweep moves)
};
ColorBassBands colorBassMeasure (const std::vector<float>& x, std::size_t from, double rate)
{
    // Levels in bands (one-pole filters: below 120 Hz, 300 Hz .. 3 kHz, above 4 kHz), dB; and how
    // much the middle's level swings (between its quiet and its loud tenths, 5 ms steps).
    ColorBassBands b;
    const double twoPi = 2.0 * juce::MathConstants<double>::pi;
    const double kLow = 1.0 - std::exp (-twoPi * 120.0 / rate), k300 = 1.0 - std::exp (-twoPi * 300.0 / rate);
    const double k3k = 1.0 - std::exp (-twoPi * 3000.0 / rate), k4k = 1.0 - std::exp (-twoPi * 4000.0 / rate);
    const double k1k = 1.0 - std::exp (-twoPi * 1000.0 / rate);
    double lo = 0.0, a1 = 0.0, a2 = 0.0, a3 = 0.0, hi = 0.0, sLow = 0.0, sMid = 0.0, sHigh = 0.0, sAll = 0.0, peak = 0.0, e = 0.0, eu = 0.0;
    std::vector<double> env, envUpper;
    for (std::size_t i = from; i < x.size(); ++i)
    {
        const double v = x[i];
        lo += kLow * (v - lo);
        a1 += k300 * (v - a1);
        a2 += k3k * (v - a2);
        hi += k4k * (v - hi);
        a3 += k1k * (v - a3);
        const double m = (a2 - a1) * (a2 - a1), u = (a2 - a3) * (a2 - a3);
        eu += 0.002 * (u - eu);
        sLow += lo * lo;
        sMid += m;
        sHigh += (v - hi) * (v - hi);
        sAll += v * v;
        peak = std::max (peak, std::abs (v));
        e += 0.002 * (m - e);
        if ((i - from) % 240 == 0)
        {
            env.push_back (e);
            envUpper.push_back (eu);
        }
    }
    const double n = std::max<double> (1.0, static_cast<double> (x.size() - from));
    const auto db = [] (double power) { return 10.0 * std::log10 (power + 1e-30); };
    b.low = db (sLow / n);
    b.mid = db (sMid / n);
    b.high = db (sHigh / n);
    b.all = db (sAll / n);
    b.peak = 20.0 * std::log10 (peak + 1e-30);
    const auto swingOf = [&db] (std::vector<double>& levels) {
        if (levels.size() <= 20)
            return 0.0;
        std::sort (levels.begin(), levels.end());
        return db (levels[levels.size() * 9 / 10]) - db (levels[levels.size() / 10]);
    };
    b.swing = swingOf (env);
    b.upperSwing = swingOf (envUpper);
    return b;
}

ColorBassBands colorBassPlay (const juce::File& file, const std::vector<std::pair<juce::String, float>>& turned, bool& finite)
{
    const double rate = 48000.0;
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    Player pl { p, {}, {} };
    const auto settle = [&] {
        for (int i = 0; i < 3000 && (p.getStatus().busy || ! p.upToDateForTests()); ++i)
        {
            pl.run (1);
            std::this_thread::sleep_for (std::chrono::milliseconds (10));
        }
    };
    p.loadSampleForTests (colorbass::bassLoop (rate), rate, "bass loop");
    CHECK (waitForBuilds (p, 1));
    p.loadSampleForTests (colorbass::bassNote (rate), rate, "bass", GssAudioProcessor::slotB);
    settle();
    CHECK (p.hasSample (GssAudioProcessor::slotB));
    juce::String error;
    CHECK (p.loadPreset (file, error));
    settle();
    for (const auto& [id, value] : turned)
        setParameter (p, id.toRawUTF8(), value);
    pl.run (4);
    const std::size_t from = pl.left.size() + static_cast<std::size_t> (0.3 * rate);
    pl.run (static_cast<int> (2.0 * rate) / block, { { 0, on (53) } });  // (F3: the pad's own root, no steps)
    finite = std::all_of (pl.left.begin(), pl.left.end(), [] (float v) { return std::isfinite (v); });
    return colorBassMeasure (pl.left, from, rate);
}

void testColorBassPresets()
{
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_plugin_tests_color_bass");
    folder.deleteRecursively();
    folder.createDirectory();
    for (const auto& preset : colorbass::presets())
    {
        const auto file = folder.getChildFile (juce::String (preset.name) + GssAudioProcessor::presetExtension);
        juce::String error;
        CHECK (colorbass::make (preset, file, error));
        bool finite = false;
        const auto b = colorBassPlay (file, {}, finite);
        std::printf ("  %-11s all %6.1f dB, peak %5.1f dBFS; below 120 Hz %6.1f, 300 Hz-3 kHz %6.1f, above 4 kHz %6.1f; the middle swings %4.1f dB\n", preset.name, b.all,
                     b.peak, b.low, b.mid, b.high, b.swing);
        CHECK (finite && b.all > -40.0 && b.peak < -0.8 && b.low > b.all - 15.0);
    }
    // Its kind, style and notes, in its file and back with it; on the hits, struck on the beat.
    const auto split = folder.getChildFile (juce::String ("Color Bass") + GssAudioProcessor::presetExtension);
    {
        const auto info = GssAudioProcessor::readPresetInfo (split);
        CHECK (info.type == "Bass" && info.style == "Color Bass" && info.notes.startsWith ("A: a bass loop"));
        GssAudioProcessor q;
        juce::String error;
        CHECK (q.loadPreset (split, error) && q.presetInfoNow().notes == info.notes && q.presetInfoNow().style == "Color Bass");
        CHECK (q.getState().getRawParameterValue ("positionHits")->load() > 0.5f && q.getState().getRawParameterValue ("beatJump")->load() > 0.5f);
    }
    // The macros: Color and Grit change the sound; Rate at its fastest strikes more often (the level swings more).
    bool finite = false;
    const auto still = colorBassPlay (split, {}, finite);
    const auto coloured = colorBassPlay (split, { { "macro5", 100.0f } }, finite);
    const auto gritty = colorBassPlay (split, { { "macro6", 100.0f } }, finite);
    const auto slow = colorBassPlay (split, { { "macro2", 0.0f } }, finite);
    const auto fast = colorBassPlay (split, { { "macro2", 100.0f } }, finite);
    std::printf ("  Color Bass's macros: Color 0 / 100 %%: 300 Hz-3 kHz %.1f / %.1f dB; Grit 0 / 100 %%: above 4 kHz %.1f / %.1f dB;\n"
                 "    Rate 0 / 43 / 100 %%: the middle swings %.1f / %.1f / %.1f dB\n",
                 still.mid, coloured.mid, still.high, gritty.high, slow.swing, still.swing, fast.swing);
    // (Color and Grit printed, not held to a size: on this test bass, with little in the middle, they move
    // about 1 dB; how much they do is for a real loop and the ear, 2026-11-23)
    CHECK (finite && coloured.all > -40.0 && gritty.all > -40.0 && slow.all > -40.0 && fast.all > -40.0);
    folder.deleteRecursively();
}

int playPreset (int argc, char** argv)
{
    if (argc < 4)
    {
        std::printf ("usage: gss_plugin_tests --play-preset <preset> <folder for the test log> [seconds] [wav to write] [sample]\n");
        return 1;
    }
    const double rate = 44100.0;
    const double seconds = argc > 4 ? std::max (1.0, juce::String (argv[4]).getDoubleValue()) : 20.0;
    const juce::File wavFile = argc > 5 ? juce::File (juce::String::fromUTF8 (argv[5])) : juce::File();
    if (wavFile != juce::File() && wavFile.exists())
    {
        std::printf ("already there, not written over: %s\n", wavFile.getFullPathName().toRawUTF8());
        return 1;
    }
    if (const auto ceiling = juce::SystemStats::getEnvironmentVariable ("GSS_GRAIN_CEILING", {}); ceiling.isNotEmpty())
        gss::Instrument::setFirstGrainWorkCeilingForTests (ceiling.getDoubleValue());
    GssAudioProcessor::setTestLogFolderForTests (juce::File (juce::String::fromUTF8 (argv[3])));
    GssAudioProcessor p;
    p.setNonRealtime (true);
    prepare (p, rate);
    if (argc > 6)
        p.loadSample (juce::File (juce::String::fromUTF8 (argv[6])));
    else
        p.loadSampleForTests (testSample (rate), rate, "test tones");
    if (! waitForBuilds (p, 1))
        return 1;
    juce::String error;
    if (! p.loadPreset (juce::File (juce::String::fromUTF8 (argv[2])), error))
    {
        std::printf ("the preset did not load: %s\n", error.toRawUTF8());
        return 1;
    }
    Player play { p, {}, {} };
    for (int i = 0; i < 3000 && (p.getStatus().busy || ! p.upToDateForTests()); ++i)  // (what the preset asks to be built again)
    {
        play.run (1);
        std::this_thread::sleep_for (std::chrono::milliseconds (10));
    }
    play.run (4);
    if (! p.startTestLog ("a preset played by gss_plugin_tests --play-preset: " + juce::String::fromUTF8 (argv[2])))
    {
        std::printf ("the test log did not start\n");
        return 1;
    }
    const std::size_t began = play.left.size();
    const int blocks = static_cast<int> (seconds * rate) / block;
    if (wavFile != juce::File())
        play.run (blocks, { { 4, on (60) }, { std::max (5, blocks - static_cast<int> (1.5 * rate) / block), off (60) } });
    else
        play.run (blocks, { { 4, on (60) } });
    p.stopTestLog();
    if (wavFile != juce::File())
    {
        juce::AudioBuffer<float> audio (2, static_cast<int> (play.left.size() - began));
        audio.copyFrom (0, 0, play.left.data() + began, audio.getNumSamples());
        audio.copyFrom (1, 0, play.right.data() + began, audio.getNumSamples());
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (new juce::FileOutputStream (wavFile), rate, 2, 24, {}, 0));
        if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples()))
        {
            std::printf ("the wav was not written: %s\n", wavFile.getFullPathName().toRawUTF8());
            return 1;
        }
        std::printf ("wav: %s (peak %.1f dBFS, %.1f dB rms)\n", wavFile.getFullPathName().toRawUTF8(),
                     static_cast<double> (juce::Decibels::gainToDecibels (audio.getMagnitude (0, audio.getNumSamples()))), play.rmsDb (began, play.left.size()));
    }
    std::printf ("%s: %s\nlog: %s\n", argv[2], p.getStatus().text.toRawUTF8(), p.testLogFolder().getFullPathName().toRawUTF8());
    GssAudioProcessor::setTestLogFolderForTests ({});
    return 0;
}

int main (int argc, char** argv)
{
    // An argument: only the tests whose names contain it.
    const juce::String only = argc > 1 ? juce::String (argv[1]) : juce::String();
    const auto run = [&] (const char* name, void (*test)()) {
        if (only.isEmpty() || juce::String (name).containsIgnoreCase (only))
            test();
    };
    std::setvbuf (stdout, nullptr, _IONBF, 0);
    juce::ScopedJuceInitialiser_GUI juce;
    // The analysis cache in a folder of the tests' own, empty at the start (not the user's).
    const auto cacheFolder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_plugin_tests_cache");
    cacheFolder.deleteRecursively();
    GssAudioProcessor::setDefaultAnalysisCacheFolderForTests (cacheFolder);
    // The settings that belong to no project: a file of the tests' own too (never the user's), not there at the start.
    gss::settings::useFile (juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("gss_plugin_tests_settings.xml"));
    gss::settings::file().deleteFile();
    GssAudioProcessor::tidyOldPresetFiles = false;      // (the user's preset files never moved by the tests; testPresetFolders turns it on for its own)
    GssAudioProcessorEditor::firstModeSimple = false;  // (the tests' editors: the full mode unless a test says otherwise)
    GssAudioProcessorEditor::fitsToScreen = false;     // (and at the design's size, whatever screen this machine has)
    if (only == "--play-preset")  // (not a test either)
    {
        const int result = playPreset (argc, argv);
        cacheFolder.deleteRecursively();
        return result;
    }
    if (only == "--make-color-bass")  // (not a test: the color bass presets written to a folder)
    {
        const int result = makeColorBassPresets (argc, argv);
        cacheFolder.deleteRecursively();
        return result;
    }
    if (only == "--automation")  // a measurement, not a test: bench/BenchAutomation.cpp
    {
        const int result = runAutomationBench (argc, argv);
        cacheFolder.deleteRecursively();
        return result;
    }
    run ("testPlaying", testPlaying);
    run ("testSwapFades", testSwapFades);
    run ("testOfflineWaits", testOfflineWaits);
    run ("testOfflineRepeats", testOfflineRepeats);
    run ("testBouncesRepeat", testBouncesRepeat);
    run ("testStateAndRate", testStateAndRate);
    run ("testRateChangeDuringAnalysis", testRateChangeDuringAnalysis);
    run ("testLoadProblems", testLoadProblems);
    run ("testHostFacts", testHostFacts);
    run ("testTestLog", testTestLog);
    run ("testNotice", testNotice);
    run ("testTheme", testTheme);
    run ("testTrackStrip", testTrackStrip);
    run ("testTracksAtTop", testTracksAtTop);
    run ("testReadableType", testReadableType);
    run ("testReadableSpace", testReadableSpace);
    run ("testVoiceAndModFit", testVoiceAndModFit);
    run ("testLightTheme", testLightTheme);
    run ("testMacroLinks", testMacroLinks);
    run ("testMacroLinking", testMacroLinking);
    run ("testPartPresets", testPartPresets);
    run ("testMacroHome", testMacroHome);
    run ("testMacroTargets", testMacroTargets);
    run ("testLfoSyncSteps", testLfoSyncSteps);
    run ("testRouting", testRouting);
    run ("testMovedControlsMove", testMovedControlsMove);
    run ("testLoopSwitch", testLoopSwitch);
    run ("testPresetFolders", testPresetFolders);
    run ("testColorBassPresets", testColorBassPresets);
    run ("testPresetPanel", testPresetPanel);
    run ("testPresetLibrary", testPresetLibrary);
    run ("testPositionOnHits", testPositionOnHits);
    run ("testChordInput", testChordInput);
    run ("testSnapToChord", testSnapToChord);
    run ("testNoiseTune", testNoiseTune);
    run ("testSceneGestures", testSceneGestures);
    run ("testNewSoundAndWindows", testNewSoundAndWindows);
    run ("testOwnHitsEachTrack", testOwnHitsEachTrack);
    run ("testSimpleMode", testSimpleMode);
    run ("testFeedbackOfNov14", testFeedbackOfNov14);
    run ("testPagesAtOnce", testPagesAtOnce);
    run ("testEditorFitsScreen", testEditorFitsScreen);
    run ("testHelpersWorkgroup", testHelpersWorkgroup);
    run ("testSpaceSideBySide", testSpaceSideBySide);
    run ("testSpaceSections", testSpaceSections);
    if (only.isNotEmpty() && juce::String ("testNoticeShots").containsIgnoreCase (only))
        testNoticeShots();
    if (only.isNotEmpty() && juce::String ("testThemeShots").containsIgnoreCase (only))
        testThemeShots();
    run ("testLayerControls", testLayerControls);
    run ("testLayersPastEight", testLayersPastEight);
    if (only.isNotEmpty() && juce::String ("testSixteenLayersLoad").containsIgnoreCase (only))  // (by name only: a measure, about a minute)
        testSixteenLayersLoad();
    run ("testPlayheadControls", testPlayheadControls);
    run ("testSampleKey", testSampleKey);
    run ("testOverviewSpectrum", testOverviewSpectrum);
    run ("testVisualModel", testVisualModel);
    run ("testLayerRails", testLayerRails);
    run ("testClassicView", testClassicView);
    run ("testTrackDrags", testTrackDrags);
    run ("testStripGrains", testStripGrains);
    run ("testTrackPiecesView", testTrackPiecesView);
    run ("testSpacePage", testSpacePage);
    run ("testSpaceMotion", testSpaceMotion);
    run ("testRoomLooks", testRoomLooks);
    run ("testSpaceObjectsView", testSpaceObjectsView);
    run ("testSpaceControls", testSpaceControls);
    run ("testSpacePresetsAndLayers", testSpacePresetsAndLayers);
    run ("testMaterialParams", testMaterialParams);
    run ("testParticleParams", testParticleParams);
    run ("testGlitchParams", testGlitchParams);
    run ("testMotionClock", testMotionClock);
    if (only.isNotEmpty() && juce::String ("testMotionParams").containsIgnoreCase (only))  // (by name only: long)
        run ("testMotionParams", testMotionParams);
    if (only.isNotEmpty() && juce::String ("testGpuView").containsIgnoreCase (only))  // (by name only: it opens a window)
        testGpuView();
    if (only.isNotEmpty() && juce::String ("testGpuStrips").containsIgnoreCase (only))  // (by name only: it opens a window)
        testGpuStrips();
    if (only.isNotEmpty() && juce::String ("testGpuAB").containsIgnoreCase (only))
        testGpuAB();
    if (only.isNotEmpty() && juce::String ("testProblemShots").containsIgnoreCase (only))
        testProblemShots();
    if (only.isNotEmpty() && juce::String ("testSpaceUiShots").containsIgnoreCase (only))
        testSpaceUiShots();
    if (only.isNotEmpty() && juce::String ("testRoomGpuShots").containsIgnoreCase (only))
        testRoomGpuShots();
    run ("testProjectSample", testProjectSample);
    run ("testAnalysisCachePlugin", testAnalysisCachePlugin);
    run ("testPresets", testPresets);
    run ("testEditor", testEditor);
    run ("testParametersOnTheirGrid", testParametersOnTheirGrid);
    run ("testABPlugin", testABPlugin);
    run ("testLayersPlugin", testLayersPlugin);
    run ("testModulationSources", testModulationSources);
    run ("testRouteRanges", testRouteRanges);
    run ("testFxMasterTargets", testFxMasterTargets);
    run ("testVoiceModPlugin", testVoiceModPlugin);
    run ("testReviewFixes", testReviewFixes);
    run ("testNewLoadCancels", testNewLoadCancels);
    run ("testHostOddities", testHostOddities);
    run ("testResampling", testResampling);
    run ("testProtectPlugin", testProtectPlugin);
    run ("testNoiseTuneMergeAndAudition", testNoiseTuneMergeAndAudition);
    run ("testGlimpses", testGlimpses);
    run ("testLayout", testLayout);
    run ("testTitleRowAfterSpace", testTitleRowAfterSpace);
    run ("testSwitchParameters", testSwitchParameters);
    run ("testBypassReleases", testBypassReleases);
    run ("testShownSnap", testShownSnap);
    run ("testLoudOutput", testLoudOutput);
    run ("testOutputStage", testOutputStage);
    run ("testPictureQuality", testPictureQuality);
    run ("testLiveLight", testLiveLight);
    cacheFolder.deleteRecursively();
    std::printf ("%s (%d failures)\n", failures == 0 ? "OK" : "FAILED", failures);
    return failures == 0 ? 0 : 1;
}

// The process's private memory (MB), for testSixteenLayersLoad. (Last in the file: nothing above
// sees the system header's names.)
#ifdef _WIN32
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
  #include <psapi.h>
#endif
double privateMb()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX counters {};
    GetProcessMemoryInfo (GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*> (&counters), sizeof counters);
    return static_cast<double> (counters.PrivateUsage) / 1048576.0;
#else
    return 0.0;
#endif
}
