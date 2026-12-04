// K9 listening comparison, the C++ side: a short melody (mono, the same notes as
// plugin/bench/k9_compare.py renders with the Python prototype) played by the instrument
// offline at grain shapes 0, 0.5 and 1, from the default asset (transients apart, real NMF).
// Defaults as decided: spray 0.15 s, transient protection 100 %, only the pitched share follows
// the keys (noise and transients stay), attack 20 ms, release 0.5 s, velocity 127 (gain 1).
//
// Usage: gss_render_compare <sample.wav> <output folder>   (writes cpp_shape<s>.wav, 32-bit float)
//        gss_render_compare <sample.wav> <output folder> layers
//   Stage 3, S3-1 listening: one long note per scene of the prototype's curve demo (proto/SPEC
//   §14.3: P0 flat, P1 offsets dark -1.5 s .. bright +1.5 s, P2 the dark half frozen, P3 speeds
//   0.5x .. 2x, P4 sprays 0.25x .. 4x, dark to bright) with the layers' own playheads, at grain
//   shapes 0.8 (as the prototype's demo) and 0.3 (the time-domain grains).
//        gss_render_compare <sample.wav> <output folder> batch2
//   Stage 3, the second batch: hold mode, controls turned while a note sounds (Position
//   scrubbed, speed swept, snap swept), the layers drawn apart at random note by note, the
//   grains' randoms.
//        gss_render_compare <sample.wav> <output folder> snap <tonic pc> <major|minor>
//   Snap strength moved while one long note sounds, the playhead held or slow (2026-11-13,
//   ARCHITECTURE 13.15), each scene twice: the note started again for it as before (_old) and
//   its streams rendered again where the grains read (_new). One gain for the folder.
//        gss_render_compare <sample.wav> <output folder> fxstems <tonic pc> <major|minor> <shape>
//   Effect listening: one phrase in the sample's key, whole (mix.wav), each layer alone
//   (layer<k>.wav) and the attacks alone (attacks.wav), with phrase.txt (proto/run_fx_demo.py).
//        gss_render_compare <sample.wav> <output folder> fxsteps <tonic pc> <major|minor> <shape> <offsets>
//   The same phrase moved by each scale-step offset (full_step<d>.wav, pitched_step<d>.wav), for
//   the engine-made staircase and prism (proto/run_fx_demo3.py).
//        gss_render_compare <sample.wav> <output folder> place <tonic pc> <major|minor> <shape>
//   Stage 5a placement listening: the same phrase with the layers' clouds placed in several ways
//   (place<n>_<name>.wav).

#include "core/asset/SlotAsset.h"
#include "core/engine/Instrument.h"
#include "core/engine/SpaceScenes.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace
{
struct Note
{
    double at, length;
    int midi;
};

// Keep in step with k9_compare.py.
const Note melody[] = { { 0.0, 0.45, 57 }, { 0.5, 0.45, 61 }, { 1.0, 0.45, 64 }, { 1.5, 0.45, 69 },
                        { 2.0, 0.9, 64 }, { 3.0, 0.45, 62 }, { 3.5, 0.45, 59 }, { 4.0, 1.4, 57 } };
constexpr double startSec = 4.0, tailSec = 0.8;
constexpr int rootMidi = 57;

bool writeWav (const juce::File& file, const juce::AudioBuffer<float>& buffer, int sr)
{
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (new juce::FileOutputStream (file), sr, 2, 32, {}, 0));  // float: nothing clipped
    return writer != nullptr && writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples());
}

// One note held for `seconds` (then its release), the latency taken out.
juce::AudioBuffer<float> holdNote (const gss::SlotAsset& asset, const gss::TimeBandLayoutTable& layouts, const gss::InstrumentSettings& s,
                                   double seconds)
{
    const int sr = asset.sampleRate, latency = 256, block = 256;
    gss::Instrument instrument;
    instrument.prepare (asset, layouts, nullptr, latency);
    instrument.setSettings (s);
    instrument.setOffline (true);
    const int held = static_cast<int> (seconds * sr), total = held + static_cast<int> ((s.releaseSec + 0.1) * sr);
    std::vector<float> l (static_cast<std::size_t> (total + latency)), r (l.size());
    for (int at = 0; at < total + latency; at += block)
    {
        const int n = std::min (block, total + latency - at);
        if (at == 0)
            instrument.noteOn (rootMidi, 0, 1.0f, 0);
        if (held >= at && held < at + n)
            instrument.noteOff (rootMidi, held - at);
        instrument.render (l.data() + at, r.data() + at, n);
    }
    juce::AudioBuffer<float> out (2, total);
    for (int i = 0; i < total; ++i)
    {
        out.setSample (0, i, l[static_cast<std::size_t> (i + latency)]);
        out.setSample (1, i, r[static_cast<std::size_t> (i + latency)]);
    }
    return out;
}

// Notes (seconds from, length) with the settings changed before each 256-sample block by
// change (seconds into the render, settings); the latency taken out.
template <typename Change>
juce::AudioBuffer<float> playChanging (const gss::SlotAsset& asset, const gss::TimeBandLayoutTable& layouts, gss::InstrumentSettings s,
                                       const std::vector<std::pair<double, double>>& notes, double seconds, Change change,
                                       bool snapRestarts = false)
{
    const int sr = asset.sampleRate, latency = 256, block = 256;
    gss::Instrument instrument;
    instrument.prepare (asset, layouts, nullptr, latency);
    instrument.setOffline (true);
    instrument.setSnapRestartsForTests (snapRestarts);
    const int total = static_cast<int> (seconds * sr);
    std::vector<float> l (static_cast<std::size_t> (total + latency)), r (l.size());
    for (int at = 0; at < total + latency; at += block)
    {
        const int n = std::min (block, total + latency - at);
        change (static_cast<double> (at) / sr, s);
        instrument.setSettings (s);
        for (const auto& [from, length] : notes)
        {
            const int on = static_cast<int> (from * sr), off = static_cast<int> ((from + length) * sr);
            if (on >= at && on < at + n)
                instrument.noteOn (rootMidi, 0, 1.0f, on - at);
            if (off >= at && off < at + n)
                instrument.noteOff (rootMidi, off - at);
        }
        instrument.render (l.data() + at, r.data() + at, n);
    }
    juce::AudioBuffer<float> out (2, total);
    for (int i = 0; i < total; ++i)
    {
        out.setSample (0, i, l[static_cast<std::size_t> (i + latency)]);
        out.setSample (1, i, r[static_cast<std::size_t> (i + latency)]);
    }
    std::printf ("  restarts %d, frames rendered again %lld\n", instrument.stats().restarts,
                 static_cast<long long> (instrument.stats().againFrames));
    return out;
}

bool writeScene (const juce::File& folder, const char* name, const juce::AudioBuffer<float>& buffer, int sr)
{
    double power = 0.0, peak = 0.0;
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            const double v = buffer.getSample (c, i);
            power += v * v;
            peak = std::max (peak, std::abs (v));
        }
    std::printf ("%s: rms %.1f dBFS, peak %.1f dBFS\n", name, 10.0 * std::log10 (power / (2.0 * buffer.getNumSamples()) + 1e-30),
                 20.0 * std::log10 (peak + 1e-30));
    if (writeWav (folder.getChildFile (name), buffer, sr))
        return true;
    std::printf ("could not write %s\n", name);
    return false;
}

// Snap strength moved while a note sounds (see the top): four ways of moving it, at grain shapes
// 0.3 (the time-domain grains alone) and 0.5 (with the tiles), each the old way and the new.
int renderSnapScenes (const gss::SlotAsset& asset, const gss::TimeBandLayoutTable& layouts, const juce::File& folder)
{
    const int sr = asset.sampleRate;
    const double length = static_cast<double> (asset.numSamples) / sr;
    const double seconds = 8.0, from = std::min (2.0, 0.2 * length);
    struct Scene
    {
        const char* name;
        bool hold;
        double speed;
        float (*snap) (double);
    };
    const Scene scenes[] = {
        { "1_hold_steps_every_half_second", true, 1.0, [] (double t) { return std::fmod (t, 1.0) < 0.5 ? 0.0f : 1.0f; } },
        { "2_hold_sweep_once_a_second", true, 1.0, [] (double t) { return 0.5f - 0.5f * static_cast<float> (std::cos (6.283185307179586 * t)); } },
        { "3_hold_random_8_a_second", true, 1.0,
          [] (double t) { return static_cast<float> (((static_cast<unsigned> (t * 8.0) + 1u) * 2654435761u >> 8) & 0xffffu) / 65535.0f; } },
        { "4_slow_playhead_sweep_once_a_second", false, 0.15, [] (double t) { return 0.5f - 0.5f * static_cast<float> (std::cos (6.283185307179586 * t)); } },
    };
    struct Take
    {
        std::string name;
        juce::AudioBuffer<float> audio;
    };
    std::vector<Take> takes;
    const std::vector<std::pair<double, double>> one { { 0.0, seconds } };
    for (const float shape : { 0.3f, 0.5f })
        for (const Scene& scene : scenes)
            for (const bool old : { true, false })
            {
                gss::InstrumentSettings s;
                s.grains.shape = shape;
                s.grains.startSec = from;
                s.grains.spraySec = 0.15;
                s.grains.speed = scene.speed;
                s.releaseSec = 0.6;
                s.playheadMode = scene.hold ? gss::PlayheadMode::hold : gss::PlayheadMode::retrigger;
                s.snapStrength = scene.snap (0.0);
                char name[128];
                std::snprintf (name, sizeof name, "shape%.1f_%s_%s.wav", static_cast<double> (shape), scene.name, old ? "old" : "new");
                std::printf ("%s:", name);
                const auto snap = scene.snap;
                takes.push_back ({ name, playChanging (asset, layouts, s, one, seconds + 0.8, [snap, seconds] (double t, gss::InstrumentSettings& x) {
                                       x.snapStrength = snap (std::min (t, seconds));
                                   }, old) });
            }
    double peak = 0.0;
    for (const Take& take : takes)
        peak = std::max (peak, static_cast<double> (take.audio.getMagnitude (0, take.audio.getNumSamples())));
    const float gain = peak > 0.0 ? static_cast<float> (std::pow (10.0, -1.0 / 20.0) / peak) : 1.0f;
    std::printf ("one gain for the folder: %+.2f dB\n", 20.0 * std::log10 (static_cast<double> (gain)));
    bool ok = true;
    for (Take& take : takes)
    {
        take.audio.applyGain (gain);
        ok = ok && writeScene (folder, take.name.c_str(), take.audio, sr);
    }
    return ok ? 0 : 1;
}

int renderBatch2 (const gss::SlotAsset& asset, const gss::TimeBandLayoutTable& layouts, const juce::File& folder)
{
    const int sr = asset.sampleRate;
    const double length = static_cast<double> (asset.numSamples) / sr;
    const double seconds = 6.0, from = std::min (2.0, 0.2 * length), to = std::max (from, std::min (length - 1.0, from + 6.0));
    std::printf ("sample %.1f s\n", length);
    gss::InstrumentSettings base;
    base.grains.startSec = from;
    base.grains.spraySec = 0.15;
    base.releaseSec = 0.6;
    const std::vector<std::pair<double, double>> one { { 0.0, seconds } };
    const auto none = [] (double, gss::InstrumentSettings&) {};
    bool ok = true;
    for (const float shape : { 0.3f, 0.8f })
    {
        gss::InstrumentSettings s = base;
        s.grains.shape = shape;
        char name[96];
        // 1. Hold: the playheads stay where the note starts.
        s.playheadMode = gss::PlayheadMode::hold;
        std::snprintf (name, sizeof name, "1_hold_shape%.1f.wav", static_cast<double> (shape));
        ok = ok && writeScene (folder, name, playChanging (asset, layouts, s, one, seconds + 0.8, none), sr);
        // 2. Hold, Position scrubbed from `from` to `to` over the note (the note starts again
        //    there, crossfaded, every 40 ms at most).
        std::snprintf (name, sizeof name, "2_hold_position_scrubbed_shape%.1f.wav", static_cast<double> (shape));
        ok = ok && writeScene (folder, name, playChanging (asset, layouts, s, one, seconds + 0.8, [&] (double t, gss::InstrumentSettings& x) {
            x.grains.startSec = from + (to - from) * std::clamp (t / seconds, 0.0, 1.0);
        }), sr);
        // 2b. For comparison, the same stretch played through (retrigger, speed (to - from) / seconds).
        s.playheadMode = gss::PlayheadMode::retrigger;
        s.grains.speed = (to - from) / seconds;
        std::snprintf (name, sizeof name, "2b_same_stretch_played_through_shape%.1f.wav", static_cast<double> (shape));
        ok = ok && writeScene (folder, name, playChanging (asset, layouts, s, one, seconds + 0.8, none), sr);
        s.grains.speed = 1.0;
        // 3. Retrigger, speed swept 0 -> 1 -> 0 (it carries on from where it reads).
        std::snprintf (name, sizeof name, "3_speed_swept_shape%.1f.wav", static_cast<double> (shape));
        ok = ok && writeScene (folder, name, playChanging (asset, layouts, s, one, seconds + 0.8, [&] (double t, gss::InstrumentSettings& x) {
            x.grains.speed = std::sin (3.14159265358979 * std::clamp (t / seconds, 0.0, 1.0));
        }), sr);
        // 4. Hold, snap strength swept 0 -> 100 % -> 0.
        s.playheadMode = gss::PlayheadMode::hold;
        std::snprintf (name, sizeof name, "4_hold_snap_swept_shape%.1f.wav", static_cast<double> (shape));
        ok = ok && writeScene (folder, name, playChanging (asset, layouts, s, one, seconds + 0.8, [&] (double t, gss::InstrumentSettings& x) {
            x.snapStrength = static_cast<float> (std::sin (3.14159265358979 * std::clamp (t / seconds, 0.0, 1.0)));
        }), sr);
        // 5. Four notes, the layers drawn apart at random, each note its own draw (offsets
        //    +-0.5 s, speeds and sprays +-1 octave).
        s.playheadMode = gss::PlayheadMode::retrigger;
        s.layerRandom = { 0.5, 1.0, 1.0 };
        std::snprintf (name, sizeof name, "5_layers_random_four_notes_shape%.1f.wav", static_cast<double> (shape));
        ok = ok && writeScene (folder, name, playChanging (asset, layouts, s, { { 0.0, 1.4 }, { 1.5, 1.4 }, { 3.0, 1.4 }, { 4.5, 1.4 } },
                                                           seconds + 0.8, none), sr);
        s.layerRandom = {};
        // 6. The grains' randoms: half backwards, a quarter an octave off, +-6 dB, panned
        //    anywhere, their skew at random; percussive envelopes.
        s.grains.reverseProbability = 0.5f;
        s.grains.octaveProbability = 0.25f;
        s.grains.volumeRandomDb = 6.0f;
        s.grains.balanceRandom = 1.0f;
        s.grains.skewRandom = 0.5f;
        s.grains.envelope = gss::GrainEnvelope::percussive;
        std::snprintf (name, sizeof name, "6_grain_randoms_shape%.1f.wav", static_cast<double> (shape));
        ok = ok && writeScene (folder, name, playChanging (asset, layouts, s, one, seconds + 0.8, none), sr);
    }
    return ok ? 0 : 1;
}

int renderLayerScenes (const gss::SlotAsset& asset, const gss::TimeBandLayoutTable& layouts, const juce::File& folder)
{
    const int sr = asset.sampleRate, n = asset.numLayers;
    const double length = static_cast<double> (asset.numSamples) / sr;
    // The notes read from 2 s on, the earliest layer 1.5 s before and the fastest at 2x.
    const double start = 2.0, seconds = std::max (2.0, std::min (12.0, (length - start - 2.0) / 2.0));
    std::printf ("sample %.1f s: notes of %.1f s from %.1f s\n", length, seconds, start);
    struct Scene
    {
        const char* name;
        int kind;  // 0 flat, 1 offsets, 2 freeze, 3 speeds, 4 sprays
    };
    const Scene scenes[] { { "P0_flat", 0 }, { "P1_offsets", 1 }, { "P2_freeze_dark", 2 }, { "P3_speeds", 3 }, { "P4_sprays", 4 } };
    for (const float shape : { 0.8f, 0.3f })
        for (const Scene& scene : scenes)
        {
            gss::InstrumentSettings s;
            s.grains.shape = shape;
            s.grains.startSec = start;
            s.grains.spraySec = 0.15;
            s.releaseSec = 0.5;
            for (int k = 0; k < n; ++k)
            {
                const double x = n > 1 ? static_cast<double> (k) / (n - 1) : 0.0, tilt = 2.0 * x - 1.0;  // -1 dark .. +1 bright
                gss::LayerPlayhead& layer = s.layers[static_cast<std::size_t> (k)];
                if (scene.kind == 1)
                    layer.offsetSec = 1.5 * tilt;
                else if (scene.kind == 2)
                    layer.frozen = x < 0.5;
                else if (scene.kind == 3)
                    layer.speedScale = std::exp2 (tilt);
                else if (scene.kind == 4)
                    layer.sprayScale = std::exp2 (2.0 * tilt);
            }
            const auto buffer = holdNote (asset, layouts, s, seconds);
            double power = 0.0, peak = 0.0;
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < buffer.getNumSamples(); ++i)
                {
                    const double v = buffer.getSample (c, i);
                    power += v * v;
                    peak = std::max (peak, std::abs (v));
                }
            char name[96];
            std::snprintf (name, sizeof name, "S3-1_%s_shape%.1f.wav", scene.name, static_cast<double> (shape));
            if (! writeWav (folder.getChildFile (name), buffer, sr))
            {
                std::printf ("could not write %s\n", name);
                return 1;
            }
            std::printf ("%s: rms %.1f dBFS, peak %.1f dBFS\n", name, 10.0 * std::log10 (power / (2.0 * buffer.getNumSamples()) + 1e-30),
                         20.0 * std::log10 (peak + 1e-30));
        }
    return 0;
}
// Stage 3's listening set (S3-4 .. S3-7): Classic curves, A -> B, noise following the key, the
// filter, pitch random, pitch bend, jumps on the beat. Held notes (or the melody), the latency
// taken out; `change` turns the controls as the note sounds.
juce::AudioBuffer<float> renderScene (const gss::SlotAsset& a, const gss::SlotAsset* b, const gss::TimeBandLayoutTable& layouts,
                                      const gss::InstrumentSettings& settings, bool melodyNotes, double seconds, bool classic, int steps,
                                      const std::function<void (double, gss::InstrumentSettings&, gss::Instrument&)>& change)
{
    const int sr = a.sampleRate, latency = 256, block = 256;
    gss::Instrument instrument;
    instrument.prepare (a, b, layouts, nullptr, latency, 0, classic, steps);
    gss::InstrumentSettings s = settings;
    instrument.setSettings (s);
    instrument.setOffline (true);
    struct Event
    {
        int at;
        bool on;
        int midi;
    };
    std::vector<Event> events;
    if (melodyNotes)
        for (const Note& n : melody)
        {
            events.push_back ({ static_cast<int> (std::lround (n.at * sr)), true, n.midi });
            events.push_back ({ static_cast<int> (std::lround ((n.at + n.length) * sr)), false, n.midi });
        }
    else
    {
        events.push_back ({ 0, true, rootMidi });
        events.push_back ({ static_cast<int> ((seconds - s.releaseSec - 0.1) * sr), false, rootMidi });
    }
    const int total = static_cast<int> (seconds * sr);
    std::vector<float> l (static_cast<std::size_t> (total + latency)), r (l.size());
    for (int at = 0; at < total + latency; at += block)
    {
        const int n = std::min (block, total + latency - at);
        if (change)
        {
            change (static_cast<double> (at) / sr, s, instrument);
            instrument.setSettings (s);
        }
        for (const Event& e : events)
            if (e.at >= at && e.at < at + n)
            {
                if (e.on)
                    instrument.noteOn (e.midi, static_cast<int> (std::lround (gss::midiToScaleSteps (e.midi, rootMidi, a.key))), 1.0f, e.at - at);
                else
                    instrument.noteOff (e.midi, e.at - at);
            }
        instrument.render (l.data() + at, r.data() + at, n);
    }
    juce::AudioBuffer<float> out (2, total);
    for (int i = 0; i < total; ++i)
    {
        out.setSample (0, i, l[static_cast<std::size_t> (i + latency)]);
        out.setSample (1, i, r[static_cast<std::size_t> (i + latency)]);
    }
    return out;
}

int renderStage3 (const gss::SlotAsset& a, const gss::SlotAsset* b, const gss::TimeBandLayoutTable& layouts, const juce::File& folder)
{
    const int sr = a.sampleRate;
    const auto base = [] (float shape) {
        gss::InstrumentSettings s;
        s.grains.shape = shape;
        s.grains.startSec = startSec;
        s.grains.spraySec = 0.15;
        s.releaseSec = 0.5;
        return s;
    };
    const auto write = [&] (const char* name, const juce::AudioBuffer<float>& buffer) {
        double power = 0.0, peak = 0.0;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < buffer.getNumSamples(); ++i)
            {
                const double v = buffer.getSample (c, i);
                power += v * v;
                peak = std::max (peak, std::abs (v));
            }
        if (! writeWav (folder.getChildFile (name), buffer, sr))
        {
            std::printf ("could not write %s\n", name);
            return false;
        }
        std::printf ("%s: rms %.1f dBFS, peak %.1f dBFS\n", name, 10.0 * std::log10 (power / (2.0 * buffer.getNumSamples()) + 1e-30),
                     20.0 * std::log10 (peak + 1e-30));
        return true;
    };
    const std::function<void (double, gss::InstrumentSettings&, gss::Instrument&)> none;
    bool ok = true;
    // 1 Classic, offset curve (highs later / earlier).
    for (const float shape : { 0.5f, 1.0f })
    {
        gss::InstrumentSettings s = base (shape);
        s.layerMode = gss::LayerMode::classic;
        s.curves.offset.tilt = 1.0f;
        char name[96];
        std::snprintf (name, sizeof name, "1_Classic_offset_highs_later_shape%.1f.wav", static_cast<double> (shape));
        ok = ok && write (name, renderScene (a, nullptr, layouts, s, true, 6.0, true, 0, none));
    }
    // 2 Classic, the highs frozen.
    {
        gss::InstrumentSettings s = base (0.8f);
        s.layerMode = gss::LayerMode::classic;
        s.curves.freeze.numPoints = 2;
        s.curves.freeze.x = { 0.45f, 0.55f };
        s.curves.freeze.y = { -1.0f, 1.0f };
        ok = ok && write ("2_Classic_highs_frozen_shape0.8.wav", renderScene (a, nullptr, layouts, s, false, 8.0, true, 0, none));
    }
    // 3 A -> B over 8 s.
    if (b != nullptr)
        for (const float shape : { 0.3f, 0.8f })
        {
            const auto sweep = [] (double t, gss::InstrumentSettings& x, gss::Instrument&) { x.mixB = static_cast<float> (std::clamp ((t - 1.0) / 6.0, 0.0, 1.0)); };
            char name[96];
            std::snprintf (name, sizeof name, "3_A_to_B_over_6s_shape%.1f.wav", static_cast<double> (shape));
            ok = ok && write (name, renderScene (a, b, layouts, base (shape), false, 8.0, false, 0, sweep));
        }
    // 4 The melody: noise and attacks staying (default) or following the key.
    for (int follow = 0; follow < 2; ++follow)
    {
        gss::InstrumentSettings s = base (0.3f);
        s.noiseFollow = s.transientFollow = static_cast<float> (follow);
        ok = ok && write (follow ? "4b_melody_noise_and_attacks_follow.wav" : "4_melody_noise_and_attacks_stay.wav",
                          renderScene (a, nullptr, layouts, s, true, 6.0, false, 0, none));
    }
    // 5 A low pass swept 200 Hz .. 8 kHz, resonance 60 %.
    {
        gss::InstrumentSettings s = base (0.3f);
        s.filter = gss::InstrumentSettings::Filter::lowPass;
        s.filterResonance = 0.6f;
        const auto sweep = [] (double t, gss::InstrumentSettings& x, gss::Instrument&) {
            x.filterHz = static_cast<float> (200.0 * std::pow (40.0, 0.5 - 0.5 * std::cos (3.14159265 * t / 4.0)));
        };
        ok = ok && write ("5_lowpass_swept.wav", renderScene (a, nullptr, layouts, s, false, 8.0, false, 0, sweep));
    }
    // 6 Pitch random: a step up or down at random, each grain / tile.
    for (const float shape : { 0.3f, 1.0f })
    {
        gss::InstrumentSettings s = base (shape);
        s.randomSteps = 1;
        char name[96];
        std::snprintf (name, sizeof name, "6_pitch_random_1_step_shape%.1f.wav", static_cast<double> (shape));
        ok = ok && write (name, renderScene (a, nullptr, layouts, s, false, 6.0, false, 1, none));
    }
    // 7 Pitch bend 0 -> +2 -> -2 -> 0 semitones (continuous), then the same in scale steps.
    for (int stepped = 0; stepped < 2; ++stepped)
    {
        const auto bend = [stepped] (double t, gss::InstrumentSettings&, gss::Instrument& instrument) {
            const double v = 2.0 * std::sin (6.283185307 * t / 6.0);
            if (stepped)
                instrument.setPitchBend (static_cast<int> (std::lround (v * 7.0 / 12.0)), 0.0f);
            else
                instrument.setPitchBend (0, static_cast<float> (v));
        };
        ok = ok && write (stepped ? "7b_pitch_bend_scale_steps_shape0.8.wav" : "7_pitch_bend_continuous_shape0.8.wav",
                          renderScene (a, nullptr, layouts, base (0.8f), false, 7.0, false, 0, bend));
    }
    // 8 Back to the start every beat at 120 bpm (0.5 s): a stutter.
    {
        int last = -1;
        const auto jump = [&last] (double t, gss::InstrumentSettings&, gss::Instrument& instrument) {
            const int beat = static_cast<int> (t / 0.5);
            if (beat != last)
            {
                if (last >= 0)
                    instrument.jumpToStart();
                last = beat;
            }
        };
        ok = ok && write ("8_jump_every_beat_shape0.3.wav", renderScene (a, nullptr, layouts, base (0.3f), false, 6.0, false, 0, jump));
    }
    return ok ? 0 : 1;
}

// Effect listening (effects under discussion, 2026-11-06): one phrase in the sample's key at
// 100 bpm (a bar each of I vi IV V, eight eighths, a long I, then the tails), rendered whole,
// each layer alone and the attacks alone (the pitched and unpitched shares at 0), for
// proto/run_fx_demo.py; phrase.txt gives the key, the beat and the notes.
// With stepOffsets (fxsteps mode): the whole phrase moved by each of those scale steps instead, as
// full_step<d>.wav (as played) and pitched_step<d>.wav (the unpitched share at 0), plus the attacks
// and phrase.txt; the unpitched share and the attacks stay where they are (they do not follow).
struct Scene
{
    std::string name;
    std::function<void (gss::InstrumentSettings&, int layers)> set;
};

int renderFxStems (const gss::SlotAsset& asset, const gss::TimeBandLayoutTable& layouts, const juce::File& folder, float shape,
                   const std::vector<int>& stepOffsets = {}, const std::vector<Scene>* scenes = nullptr, double finalBeats = 6.0)
{
    const int sr = asset.sampleRate, latency = 256, block = 256;
    const double beat = 0.6;
    struct Step
    {
        double at, length;
        int steps;
    };
    std::vector<Step> phrase;
    double t = 0.0;
    for (const int d : { 0, 5, 3, 4 })
    {
        phrase.push_back ({ t, 4.0 * beat, d });
        t += 4.0 * beat;
    }
    for (const int d : { 0, 2, 4, 7, 4, 2, 1, -1 })
    {
        phrase.push_back ({ t, 0.45 * beat, d });
        t += 0.5 * beat;
    }
    phrase.push_back ({ t, finalBeats * beat, 0 });  // (the SPACE scenes: held longer, the movements' whole paths)
    t += finalBeats * beat;
    const double seconds = t + 4.5;
    const int tonic = 48 + asset.key.rootPc;
    struct Event
    {
        int at;
        bool on;
        int midi, steps;
    };
    std::vector<Event> events;
    for (const Step& p : phrase)
    {
        const int midi = tonic + gss::degreeOffset (p.steps, asset.key);
        events.push_back ({ static_cast<int> (std::lround (p.at * sr)), true, midi, p.steps });
        events.push_back ({ static_cast<int> (std::lround ((p.at + p.length) * sr)), false, midi, p.steps });
    }
    std::stable_sort (events.begin(), events.end(), [] (const Event& x, const Event& y) { return x.at < y.at || (x.at == y.at && ! x.on && y.on); });

    gss::InstrumentSettings base;
    base.grains.shape = shape;
    base.grains.startSec = std::min (4.0, 0.3 * asset.numSamples / sr);
    base.attackSec = 0.02;
    base.releaseSec = 0.8;
    base.sustain = 1.0f;
    const int total = static_cast<int> (seconds * sr);
    const auto render = [&] (const gss::InstrumentSettings& s, int offset = 0) {
        gss::Instrument instrument;
        instrument.prepare (asset, nullptr, layouts, nullptr, latency, 0, false, 0, gss::Instrument::prismCopiesFor (s));  // (stage 5d: the prism's copies)
        instrument.setSettings (s);
        instrument.setOffline (true);
        std::vector<float> l (static_cast<std::size_t> (total + latency)), r (l.size());
        for (int at = 0; at < total + latency; at += block)
        {
            const int n = std::min (block, total + latency - at);
            for (const Event& e : events)
                if (e.at >= at && e.at < at + n)
                {
                    const int midi = offset == 0 ? e.midi : tonic + gss::degreeOffset (e.steps + offset, asset.key);
                    if (e.on)
                        instrument.noteOn (midi, e.steps + offset, 1.0f, e.at - at);
                    else
                        instrument.noteOff (midi, e.at - at);
                }
            instrument.render (l.data() + at, r.data() + at, n);
        }
        juce::AudioBuffer<float> out (2, total);
        for (int i = 0; i < total; ++i)
        {
            out.setSample (0, i, l[static_cast<std::size_t> (i + latency)]);
            out.setSample (1, i, r[static_cast<std::size_t> (i + latency)]);
        }
        return out;
    };

    juce::String text;
    text << "key " << asset.key.rootPc << " " << static_cast<int> (asset.key.mode) << "\n"
         << "sr " << sr << "\nbeat " << beat << "\ntonic " << tonic << "\nlayers " << asset.numLayers << "\nshape " << shape << "\n";
    for (const Step& p : phrase)
        text << "note " << p.at << " " << p.length << " " << p.steps << " " << tonic + gss::degreeOffset (p.steps, asset.key) << "\n";
    if (scenes != nullptr)
    {
        // Placement scenes: the phrase as it is with each scene's settings on top.
        bool ok = true;
        for (const Scene& scene : *scenes)
        {
            gss::InstrumentSettings s = base;
            scene.set (s, asset.numLayers);
            ok = ok && writeScene (folder, (scene.name + ".wav").c_str(), render (s), sr);
        }
        return ok && folder.getChildFile ("phrase.txt").replaceWithText (text) ? 0 : 1;
    }
    gss::InstrumentSettings attacksOnly = base;
    attacksOnly.pitchedGain = 0.0f;
    attacksOnly.noiseGain = 0.0f;
    if (! stepOffsets.empty())
    {
        gss::InstrumentSettings pitched = base;
        pitched.noiseGain = 0.0f;
        bool ok = writeScene (folder, "attacks.wav", render (attacksOnly), sr);
        for (const int d : stepOffsets)
        {
            ok = ok && writeScene (folder, ("full_step" + std::to_string (d) + ".wav").c_str(), render (base, d), sr);
            ok = ok && writeScene (folder, ("pitched_step" + std::to_string (d) + ".wav").c_str(), render (pitched, d), sr);
        }
        return ok && folder.getChildFile ("phrase.txt").replaceWithText (text) ? 0 : 1;
    }
    const juce::AudioBuffer<float> mix = render (base);
    bool ok = writeScene (folder, "mix.wav", mix, sr);
    const auto powerOf = [total] (const juce::AudioBuffer<float>& x) {
        double p = 0.0;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < total; ++i)
                p += static_cast<double> (x.getSample (c, i)) * x.getSample (c, i);
        return p;
    };
    double layersPower = 0.0;
    for (int k = 0; k < asset.numLayers; ++k)
    {
        gss::InstrumentSettings s = base;
        for (int j = 0; j < gss::InstrumentSettings::maxLayers; ++j)
            s.layers[static_cast<std::size_t> (j)].gain = j == k ? 1.0f : 0.0f;
        const juce::AudioBuffer<float> layer = render (s);
        layersPower += powerOf (layer);
        ok = ok && writeScene (folder, ("layer" + std::to_string (k) + ".wav").c_str(), layer, sr);
    }
    ok = ok && writeScene (folder, "attacks.wav", render (attacksOnly), sr);
    // Each layer alone draws its grains apart from the whole's, so the layers do not add up to the
    // whole sample for sample; their powers do (the layers add in power).
    std::printf ("the layers' powers added up against the mix's: %+.2f dB\n", 10.0 * std::log10 ((layersPower + 1e-30) / (powerOf (mix) + 1e-30)));
    ok = ok && folder.getChildFile ("phrase.txt").replaceWithText (text);
    return ok ? 0 : 1;
}
} // namespace

int main (int argc, char** argv)
{
    if (argc < 3)
    {
        std::printf ("usage: gss_render_compare <sample.wav> <output folder>\n");
        return 1;
    }
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (juce::File (juce::String::fromUTF8 (argv[1]))));
    if (reader == nullptr || reader->lengthInSamples <= 0)
    {
        std::printf ("cannot read %s\n", argv[1]);
        return 1;
    }
    const int sr = static_cast<int> (reader->sampleRate);
    const int length = static_cast<int> (reader->lengthInSamples);
    juce::AudioBuffer<float> source (2, length);
    reader->read (&source, 0, length, 0, true, reader->numChannels > 1);
    const float* channels[2] = { source.getReadPointer (0), source.getReadPointer (1) };
    gss::Key key { 9, gss::Mode::major };
    const bool fxSteps = argc > 3 && std::string (argv[3]) == "fxsteps";
    const bool placeScenes = argc > 3 && std::string (argv[3]) == "place";
    const bool motionScenes = argc > 3 && std::string (argv[3]) == "motion";
    const bool spaceScenes = argc > 3 && std::string (argv[3]) == "scenes";
    const bool clockScenes = argc > 3 && std::string (argv[3]) == "clocks";
    const bool materialScenes = argc > 3 && std::string (argv[3]) == "material";
    const bool particleScenes = argc > 3 && std::string (argv[3]) == "particle";
    const bool objectScenes = argc > 3 && std::string (argv[3]) == "objects";
    const bool snapScenes = argc > 3 && std::string (argv[3]) == "snap";
    const bool fxStems = argc > 3
                      && (std::string (argv[3]) == "fxstems" || fxSteps || placeScenes || motionScenes || spaceScenes || clockScenes || materialScenes
                          || particleScenes || objectScenes);
    if ((fxStems || snapScenes) && argc > 4)
    {
        char* end = nullptr;
        const long pc = std::strtol (argv[4], &end, 10);
        if (end == argv[4] || *end != '\0' || pc < 0 || pc > 11)
        {
            std::printf ("fxstems: the tonic is a pitch class from 0 to 11 (0 = C, 9 = A), not %s\n", argv[4]);
            return 1;
        }
        key.rootPc = static_cast<int> (pc);
    }
    if ((fxStems || snapScenes) && argc > 5)
    {
        const std::string mode (argv[5]);
        if (mode != "major" && mode != "minor")
        {
            std::printf ("fxstems: the mode is major or minor, not %s\n", argv[5]);
            return 1;
        }
        key.mode = mode == "minor" ? gss::Mode::minor : gss::Mode::major;
    }
    gss::AssetBuildTimes times;
    const gss::SlotAsset asset = gss::buildSlotAsset (channels, 2, length, sr, key, {}, &times);
    std::printf ("asset: %.1f s of audio analysed in %.2f s\n", static_cast<double> (length) / sr, times.total);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    {
        gss::LayerShareTable shares;
        shares.build (asset);
        double plain = 0.0, moved = 0.0;
        int count = 0;
        for (double t = 0.5; t < static_cast<double> (length) / sr - 0.5; t += 0.5, ++count)
        {
            plain += 10.0 * std::log10 (shares.share (t, 0.25, false));
            moved += 10.0 * std::log10 (shares.share (t, 0.25, true));
        }
        std::printf ("layers' share of the source power: %.2f dB on average, %.2f dB once the pitched shares moved\n", plain / count, moved / count);
    }

    const juce::File folder (juce::String::fromUTF8 (argv[2]));
    folder.createDirectory();
    if (fxStems)
    {
        std::vector<int> offsets;
        if (fxSteps)
        {
            // argv[7]: the scale-step offsets, comma separated (e.g. -7,-6,...,13)
            for (const juce::String& part : juce::StringArray::fromTokens (juce::String (argc > 7 ? argv[7] : ""), ",", ""))
                if (part.trim().isNotEmpty() && part.trim().containsOnly ("-0123456789"))
                    offsets.push_back (part.trim().getIntValue());
            if (offsets.empty())
            {
                std::printf ("fxsteps: give the scale-step offsets after the shape, comma separated\n");
                return 1;
            }
        }
        const float shape = argc > 6 ? std::clamp (static_cast<float> (std::atof (argv[6])), 0.0f, 1.0f) : 0.6f;
        if (spaceScenes || clockScenes)
        {
            // The SPACE page's scenes (2026-11-07, SpaceScenes.h) as the plug-in sets them, a bar
            // the phrase's (four beats); its last note held 16 beats. "clocks" (2026-11-08): the
            // scenes whose clouds move, each with every note starting it again (retrig) and running
            // free (the render's own time from its start).
            std::vector<Scene> scenes;
            for (int i = 0; i < gss::numSpaceScenes; ++i)
            {
                std::string name = gss::spaceScene (i, 1).name;
                for (auto& ch : name)
                    ch = static_cast<char> (std::tolower (static_cast<unsigned char> (ch)));
                const std::string stem = "scene" + std::to_string (i) + "_" + name;
                if (! clockScenes)
                    scenes.push_back ({ stem, [i] (gss::InstrumentSettings& s, int n) { gss::applySpaceScene (gss::spaceScene (i, n), s, 2.4f); } });
                else if (gss::spaceScene (i, 1).motions[0].movesCloud())
                    for (const gss::MotionClock clock : { gss::MotionClock::retrig, gss::MotionClock::free })
                        scenes.push_back ({ stem + (clock == gss::MotionClock::retrig ? "_retrig" : "_free"), [i, clock] (gss::InstrumentSettings& s, int n) {
                                               gss::applySpaceScene (gss::spaceScene (i, n), s, 2.4f);
                                               for (auto& m : s.motions)
                                                   m.clock = clock;
                                               s.wholeMotion.clock = clock;
                                           } });
            }
            return renderFxStems (asset, layouts, folder, shape, {}, &scenes, 16.0);
        }
        if (materialScenes)
        {
            // Stage 5c (2026-11-08): each layer's material, the same on every layer (Material.h):
            // the stretch apart and together, the skeleton and the shadow, the exciter, and two of
            // them together; the first dry.
            const auto with = [] (float stretch, gss::Strip strip, float amount, float excite, bool inKey = true) {
                return [=] (gss::InstrumentSettings& s, int) {
                    gss::LayerMaterial m;
                    m.stretch = stretch;
                    m.stretchInKey = inKey;
                    m.strip = strip;
                    m.stripAmount = amount;
                    m.excite = excite;
                    s.materials.fill (m);
                    s.wholeMaterial = m;
                };
            };
            const std::vector<Scene> scenes {
                { "material00_dry", with (0.0f, gss::Strip::none, 0.5f, 0.0f) },
                { "material01_stretch_apart_40", with (0.4f, gss::Strip::none, 0.5f, 0.0f) },
                { "material02_stretch_apart_100", with (1.0f, gss::Strip::none, 0.5f, 0.0f) },
                { "material03_stretch_together_60", with (-0.6f, gss::Strip::none, 0.5f, 0.0f) },
                { "material04_skeleton_50", with (0.0f, gss::Strip::skeleton, 0.5f, 0.0f) },
                { "material05_skeleton_100", with (0.0f, gss::Strip::skeleton, 1.0f, 0.0f) },
                { "material06_shadow_30", with (0.0f, gss::Strip::shadow, 0.3f, 0.0f) },
                { "material07_shadow_70", with (0.0f, gss::Strip::shadow, 0.7f, 0.0f) },
                { "material08_excite_40", with (0.0f, gss::Strip::none, 0.5f, 0.4f) },
                { "material09_excite_100", with (0.0f, gss::Strip::none, 0.5f, 1.0f) },
                { "material10_skeleton_excite", with (0.0f, gss::Strip::skeleton, 0.8f, 0.7f) },
                { "material11_stretch_excite", with (0.5f, gss::Strip::none, 0.5f, 0.6f) },
                { "material12_stretch_free_apart_60", with (0.6f, gss::Strip::none, 0.5f, 0.0f, false) },
                { "material13_stretch_free_apart_100", with (1.0f, gss::Strip::none, 0.5f, 0.0f, false) },
                { "material14_stretch_free_together_60", with (-0.6f, gss::Strip::none, 0.5f, 0.0f, false) },
                { "material15_free_skeleton_excite", with (0.7f, gss::Strip::skeleton, 0.7f, 0.5f, false) },
            };
            return renderFxStems (asset, layouts, folder, shape, {}, &scenes);
        }
        if (objectScenes)
        {
            // Stage 5e (2026-11-08): the room's objects. The gravity well: where the layers are, beside
            // them (the layers fanned out, the well to the right), far behind with the layers spread
            // through the room; a moving cloud passing it. The first dry.
            const auto fan = [] (gss::InstrumentSettings& s, int n, float z, float spread) {
                for (int k = 0; k < n && k < gss::InstrumentSettings::maxLayers; ++k)
                    s.places[static_cast<std::size_t> (k)] = { n > 1 ? -0.8f + 1.6f * static_cast<float> (k) / static_cast<float> (n - 1) : 0.0f, z, spread };
            };
            const auto well = [] (float amount, float x, float z, float size) {
                return [=] (gss::InstrumentSettings& s) { s.well = { amount, x, z, size }; };
            };
            const std::vector<Scene> scenes {
                { "objects00_dry", [] (gss::InstrumentSettings&, int) {} },
                { "objects01_well_at_the_cloud_60", [well] (gss::InstrumentSettings& s, int) { well (0.6f, 0.0f, 0.0f, 0.5f) (s); } },
                { "objects02_well_at_the_cloud_100", [well] (gss::InstrumentSettings& s, int) { well (1.0f, 0.0f, 0.0f, 0.5f) (s); } },
                { "objects03_well_right_layers_fanned", [fan, well] (gss::InstrumentSettings& s, int n) {
                      fan (s, n, 0.2f, 0.3f);
                      well (1.0f, 0.6f, 0.2f, 0.45f) (s);
                  } },
                { "objects04_well_behind_layers_spread", [fan, well] (gss::InstrumentSettings& s, int n) {
                      fan (s, n, 0.5f, 0.8f);
                      well (1.0f, 0.0f, 0.85f, 0.5f) (s);
                  } },
                { "objects06_fog_layers_far", [fan] (gss::InstrumentSettings& s, int n) {
                      fan (s, n, 0.8f, 0.3f);
                      s.room.fog = { 0.8f, 0.5f, 0.5f };
                  } },
                { "objects07_fog_near_to_far_long_tail", [] (gss::InstrumentSettings& s, int n) {
                      for (int k = 0; k < n && k < gss::InstrumentSettings::maxLayers; ++k)
                          s.places[static_cast<std::size_t> (k)] = { n > 1 ? -0.6f + 1.2f * static_cast<float> (k) / static_cast<float> (n - 1) : 0.0f,
                                                                     n > 1 ? static_cast<float> (k) / static_cast<float> (n - 1) : 0.5f, 0.2f };
                      s.room.fog = { 1.0f, 0.85f, 0.5f };
                  } },
                { "objects08_fog_far_free_tail", [fan] (gss::InstrumentSettings& s, int n) {
                      fan (s, n, 0.8f, 0.3f);
                      s.room.fog = { 0.8f, 0.7f, 0.0f };
                  } },
                { "objects09_fog_far_tail_in_key", [fan] (gss::InstrumentSettings& s, int n) {
                      fan (s, n, 0.8f, 0.3f);
                      s.room.fog = { 0.8f, 0.7f, 1.0f };
                  } },
                { "objects10_recede_into_the_fog", [fan] (gss::InstrumentSettings& s, int n) {
                      fan (s, n, 0.2f, 0.4f);
                      for (int k = 0; k < n && k < gss::InstrumentSettings::maxLayers; ++k)
                      {
                          gss::GrainMotion m;
                          m.kind = gss::Motion::recede;
                          m.amount = 0.8f;
                          s.motions[static_cast<std::size_t> (k)] = m;
                      }
                      s.room.fog = { 1.0f, 0.6f, 0.6f };
                  } },
                { "objects11_strings_in_key", [fan] (gss::InstrumentSettings& s, int n) {
                      fan (s, n, 0.65f, 0.3f);
                      s.room.strings = { 0.8f, 0.65f, gss::StringTuning::key, 0.5f };
                  } },
                { "objects12_strings_chord_long", [fan] (gss::InstrumentSettings& s, int n) {
                      fan (s, n, 0.65f, 0.3f);
                      s.room.strings = { 0.8f, 0.65f, gss::StringTuning::chord, 0.8f };
                  } },
                { "objects13_glass_a_where_the_layers_are", [fan] (gss::InstrumentSettings& s, int n) {
                      fan (s, n, 0.4f, 0.2f);
                      s.room.panes[0] = { 0.8f, 0.0f, 0.4f, 0.9f, gss::GlassColour::a };
                  } },
                { "objects14_glass_three_panes_a_i_chord", [fan] (gss::InstrumentSettings& s, int n) {
                      fan (s, n, 0.4f, 0.2f);
                      s.room.panes[0] = { 0.8f, -0.6f, 0.4f, 0.35f, gss::GlassColour::a };
                      s.room.panes[1] = { 0.8f, 0.0f, 0.4f, 0.35f, gss::GlassColour::i };
                      s.room.panes[2] = { 0.8f, 0.6f, 0.4f, 0.35f, gss::GlassColour::chord };
                  } },
                { "objects15_swing_through_glass_o", [fan] (gss::InstrumentSettings& s, int n) {
                      fan (s, n, 0.4f, 0.2f);
                      for (int k = 0; k < n && k < gss::InstrumentSettings::maxLayers; ++k)
                      {
                          gss::GrainMotion m;
                          m.kind = gss::Motion::swing;
                          m.amount = 0.8f;
                          s.motions[static_cast<std::size_t> (k)] = m;
                      }
                      s.room.panes[0] = { 0.9f, 0.6f, 0.4f, 0.4f, gss::GlassColour::o };
                  } },
                { "objects16_whole_room", [fan] (gss::InstrumentSettings& s, int n) {
                      fan (s, n, 0.55f, 0.4f);
                      s.room.fog = { 0.6f, 0.6f, 0.6f };
                      s.room.strings = { 0.6f, 0.75f, gss::StringTuning::chord, 0.6f };
                      s.room.panes[0] = { 0.7f, -0.5f, 0.45f, 0.35f, gss::GlassColour::e };
                      s.room.panes[1] = { 0.7f, 0.5f, 0.45f, 0.35f, gss::GlassColour::chord };
                      s.well = { 0.7f, 0.0f, 0.9f, 0.35f };
                  } },
                { "objects05_swing_through_the_well", [fan, well] (gss::InstrumentSettings& s, int n) {
                      fan (s, n, 0.3f, 0.3f);
                      for (int k = 0; k < n && k < gss::InstrumentSettings::maxLayers; ++k)
                      {
                          gss::GrainMotion m;
                          m.kind = gss::Motion::swing;
                          m.amount = 0.8f;
                          s.motions[static_cast<std::size_t> (k)] = m;
                      }
                      well (1.0f, 0.7f, 0.35f, 0.35f) (s);
                  } },
            };
            return renderFxStems (asset, layouts, folder, shape, {}, &scenes);
        }
        if (particleScenes)
        {
            // Stage 5d (2026-11-08): each layer's particle stage, the same on every layer
            // (ParticleFx.h): the dispersion in each order, the prism's chords, the Doppler shift
            // with the motions that move in depth (the layers a little apart and away, as the motion
            // renders, so the clouds have room); the first dry. The tiles (shapes from 0.6) have no
            // Doppler: those scenes left out there.
            const auto spread = [] (gss::InstrumentSettings& s, int n) {
                for (int k = 0; k < n && k < gss::InstrumentSettings::maxLayers; ++k)
                    s.places[static_cast<std::size_t> (k)] = { n > 1 ? -0.4f + 0.8f * static_cast<float> (k) / static_cast<float> (n - 1) : 0.0f, 0.2f, 0.3f };
            };
            const auto particles = [] (float disperseMs, gss::DisperseOrder order, gss::PrismChord chord, float width, float amount) {
                return [=] (gss::InstrumentSettings& s, int) {
                    gss::LayerParticle q;
                    q.disperseSec = disperseMs / 1000.0f;
                    q.order = order;
                    q.prism = chord;
                    q.prismWidth = width;
                    q.prismAmount = amount;
                    s.particles.fill (q);
                    s.wholeParticle = q;
                };
            };
            const auto moving = [spread] (gss::Motion kind, float amount, bool doppler) {
                return [=] (gss::InstrumentSettings& s, int n) {
                    spread (s, n);
                    for (int k = 0; k < n && k < gss::InstrumentSettings::maxLayers; ++k)
                    {
                        gss::GrainMotion m;
                        m.kind = kind;
                        m.amount = amount;
                        m.barSec = 2.4f;  // (a bar of the phrase)
                        m.phase = static_cast<float> (k) * 1.7f;
                        m.doppler = doppler;
                        s.motions[static_cast<std::size_t> (k)] = m;
                        s.wholeMotion = m;
                    }
                };
            };
            using O = gss::DisperseOrder;
            using C = gss::PrismChord;
            std::vector<Scene> scenes {
                { "particle00_dry", [] (gss::InstrumentSettings&, int) {} },
                { "particle01_disperse_random_150ms", particles (150.0f, O::random, C::off, 0.5f, 0.5f) },
                { "particle02_disperse_low_first_250ms", particles (250.0f, O::lowFirst, C::off, 0.5f, 0.5f) },
                { "particle03_disperse_high_first_250ms", particles (250.0f, O::highFirst, C::off, 0.5f, 0.5f) },
                { "particle04_prism_3rd_5th_50", particles (0.0f, O::random, C::thirdFifth, 0.7f, 0.5f) },
                { "particle05_prism_5th_8ve_60", particles (0.0f, O::random, C::fifthOctave, 0.8f, 0.6f) },
                { "particle06_prism_8ve_down_5th_50", particles (0.0f, O::random, C::lowOctaveFifth, 0.6f, 0.5f) },
                { "particle07_prism_3rd_5th_8ve_100", particles (0.0f, O::random, C::thirdFifthOctave, 1.0f, 1.0f) },
                { "particle08_orbit_no_doppler", moving (gss::Motion::orbit, 0.8f, false) },
                { "particle09_orbit_doppler", moving (gss::Motion::orbit, 0.8f, true) },
                { "particle10_recede_doppler", moving (gss::Motion::recede, 0.7f, true) },
                { "particle11_approach_doppler", moving (gss::Motion::approach, 0.7f, true) },
                { "particle12_breathe_doppler", moving (gss::Motion::breathe, 0.9f, true) },
                { "particle13_disperse_and_prism", [particles] (gss::InstrumentSettings& s, int n) {
                      particles (200.0f, O::random, C::thirdFifth, 0.7f, 0.4f) (s, n);
                  } },
            };
            if (shape >= 0.6f)
                scenes.erase (std::remove_if (scenes.begin(), scenes.end(),
                                              [] (const Scene& sc) { return sc.name.find ("doppler") != std::string::npos; }),
                              scenes.end());
            return renderFxStems (asset, layouts, folder, shape, {}, &scenes);
        }
        if (motionScenes)
        {
            // Stage 5b: each motion on every layer, the layers a little apart (fanned -0.5 .. 0.5,
            // a little away, spread 0.3) so the clouds have room to move; the first still.
            const auto fan = [] (int k, int layers) { return layers > 1 ? -0.5f + 1.0f * static_cast<float> (k) / static_cast<float> (layers - 1) : 0.0f; };
            const auto with = [fan] (gss::Motion kind, gss::Flow flow, float amount) {
                return [fan, kind, flow, amount] (gss::InstrumentSettings& s, int n) {
                    for (int k = 0; k < n && k < gss::InstrumentSettings::maxLayers; ++k)
                    {
                        s.places[static_cast<std::size_t> (k)] = { fan (k, n), 0.2f, 0.3f };
                        gss::GrainMotion m;
                        m.kind = kind;
                        m.flow = flow;
                        m.amount = amount;
                        m.barSec = 2.0f;  // (a bar at 120 bpm)
                        m.phase = static_cast<float> (k) * 1.7f;
                        s.motions[static_cast<std::size_t> (k)] = m;
                        s.wholeMotion = m;
                    }
                };
            };
            const std::vector<Scene> scenes {
                { "motion0_still", with (gss::Motion::none, gss::Flow::none, 0.5f) },
                { "motion1_orbit", with (gss::Motion::orbit, gss::Flow::none, 0.7f) },
                { "motion2_swing", with (gss::Motion::swing, gss::Flow::none, 0.8f) },
                { "motion3_drift", with (gss::Motion::drift, gss::Flow::none, 0.6f) },
                { "motion4_breathe", with (gss::Motion::breathe, gss::Flow::none, 0.8f) },
                { "motion5_bloom_rise", with (gss::Motion::bloom, gss::Flow::rise, 0.6f) },
                { "motion6_recede_fall", with (gss::Motion::recede, gss::Flow::fall, 0.6f) },
                { "motion7_approach", with (gss::Motion::approach, gss::Flow::none, 0.7f) },
                { "motion8_swarm", with (gss::Motion::swarm, gss::Flow::none, 0.8f) },
                { "motion9_spectral", with (gss::Motion::spectral, gss::Flow::none, 0.8f) },
            };
            return renderFxStems (asset, layouts, folder, shape, {}, &scenes);
        }
        if (placeScenes)
        {
            // Stage 5a: the layers fanned out left to right (x from -0.9 to 0.9 in layer order).
            const auto fan = [] (int k, int layers) { return layers > 1 ? -0.9f + 1.8f * static_cast<float> (k) / static_cast<float> (layers - 1) : 0.0f; };
            const std::vector<Scene> scenes {
                { "place1_dry", [] (gss::InstrumentSettings&, int) {} },
                { "place2_fan", [fan] (gss::InstrumentSettings& s, int n) {
                      for (int k = 0; k < n && k < gss::InstrumentSettings::maxLayers; ++k)
                          s.places[static_cast<std::size_t> (k)] = { fan (k, n), 0.0f, 0.0f };
                  } },
                { "place3_fan_spread", [fan] (gss::InstrumentSettings& s, int n) {
                      for (int k = 0; k < n && k < gss::InstrumentSettings::maxLayers; ++k)
                          s.places[static_cast<std::size_t> (k)] = { fan (k, n), 0.0f, 0.5f };
                  } },
                { "place4_one_wide_cloud", [] (gss::InstrumentSettings& s, int n) {
                      for (int k = 0; k < n && k < gss::InstrumentSettings::maxLayers; ++k)
                          s.places[static_cast<std::size_t> (k)] = { 0.0f, 0.3f, 1.0f };
                  } },
                { "place5_fan_near_far", [fan] (gss::InstrumentSettings& s, int n) {
                      for (int k = 0; k < n && k < gss::InstrumentSettings::maxLayers; ++k)
                          s.places[static_cast<std::size_t> (k)] = { fan (k, n), k % 2 == 0 ? 0.0f : 0.9f, 0.3f };
                  } },
                { "place6_all_far", [] (gss::InstrumentSettings& s, int n) {
                      for (int k = 0; k < n && k < gss::InstrumentSettings::maxLayers; ++k)
                          s.places[static_cast<std::size_t> (k)] = { 0.0f, 1.0f, 0.3f };
                  } },
                { "place7_attacks_own_near", [] (gss::InstrumentSettings& s, int n) {
                      for (int k = 0; k < n && k < gss::InstrumentSettings::maxLayers; ++k)
                          s.places[static_cast<std::size_t> (k)] = { 0.0f, 0.8f, 0.8f };
                      s.attackOwnPlace = true;
                      s.attackPlace = { 0.0f, 0.0f, 0.1f };
                  } },
                { "place8_attacks_follow_far", [] (gss::InstrumentSettings& s, int n) {
                      for (int k = 0; k < n && k < gss::InstrumentSettings::maxLayers; ++k)
                          s.places[static_cast<std::size_t> (k)] = { 0.0f, 0.8f, 0.8f };
                  } },
            };
            return renderFxStems (asset, layouts, folder, shape, {}, &scenes);
        }
        return renderFxStems (asset, layouts, folder, shape, offsets);
    }
    if (argc > 3 && std::string (argv[3]) == "layers")
        return renderLayerScenes (asset, layouts, folder);
    if (argc > 3 && std::string (argv[3]) == "batch2")
        return renderBatch2 (asset, layouts, folder);
    if (snapScenes)
        return renderSnapScenes (asset, layouts, folder);
    if (argc > 3 && std::string (argv[3]) == "stage3")
    {
        // B (optional): a second sample, its key A major as the first's.
        std::unique_ptr<gss::SlotAsset> b;
        if (argc > 4)
            if (std::unique_ptr<juce::AudioFormatReader> rb (formats.createReaderFor (juce::File (juce::String::fromUTF8 (argv[4])))); rb != nullptr)
            {
                const int lb = static_cast<int> (rb->lengthInSamples);
                juce::AudioBuffer<float> sb (2, lb);
                rb->read (&sb, 0, lb, 0, true, rb->numChannels > 1);
                juce::AudioBuffer<float> at;
                const juce::AudioBuffer<float>* use = &sb;
                if (static_cast<int> (rb->sampleRate) != sr)
                    std::printf ("B at another rate: left out\n");
                else
                {
                    const float* cb[2] = { use->getReadPointer (0), use->getReadPointer (1) };
                    b = std::make_unique<gss::SlotAsset> (gss::buildSlotAsset (cb, 2, lb, sr, key, {}));
                }
            }
        if (argc > 5 && std::string (argv[5]) == "check" && b != nullptr)
        {
            // B's level as part B against B on its own (slot A), matching off and on.
            for (const float shape : { 0.3f, 0.8f })
            {
                gss::InstrumentSettings s;
                s.grains.shape = shape;
                s.grains.startSec = startSec;
                const std::function<void (double, gss::InstrumentSettings&, gss::Instrument&)> none;
                const auto rms = [] (const juce::AudioBuffer<float>& x) {
                    double p = 0.0;
                    for (int c = 0; c < 2; ++c)
                        for (int i = x.getNumSamples() / 4; i < x.getNumSamples() * 3 / 4; ++i)
                            p += static_cast<double> (x.getSample (c, i)) * x.getSample (c, i);
                    return 10.0 * std::log10 (p / x.getNumSamples() + 1e-30);
                };
                gss::InstrumentSettings sb = s;
                sb.grains.startSec = startSec * b->numSamples / asset.numSamples;
                sb.grains.speed = static_cast<double> (b->numSamples) / asset.numSamples;
                const double bAlone = rms (renderScene (*b, nullptr, layouts, sb, false, 6.0, false, 0, none));
                const double aAlone = rms (renderScene (asset, nullptr, layouts, s, false, 6.0, false, 0, none));
                s.mixB = 1.0f;
                s.matchLevels = false;
                const double bPart = rms (renderScene (asset, b.get(), layouts, s, false, 6.0, false, 0, none));
                s.matchLevels = true;
                const double bMatched = rms (renderScene (asset, b.get(), layouts, s, false, 6.0, false, 0, none));
                std::printf ("shape %.1f: A alone %.1f dB, B alone %.1f, B as part B unmatched %.1f, matched %.1f\n", shape, aAlone, bAlone, bPart, bMatched);
            }
            return 0;
        }
        return renderStage3 (asset, b.get(), layouts, folder);
    }
    const Note& last = melody[sizeof melody / sizeof melody[0] - 1];
    const int total = static_cast<int> ((last.at + last.length + tailSec) * sr);
    for (const float shape : { 0.0f, 0.5f, 1.0f })
    {
        gss::Instrument instrument;
        const int latency = 256;
        instrument.prepare (asset, layouts, nullptr, latency);
        gss::InstrumentSettings s;
        s.grains.shape = shape;
        s.grains.startSec = startSec;
        s.grains.spraySec = 0.15;
        // As the prototype's ShapeProgram and its grains (stated, not left to the defaults).
        s.grains.speed = 1.0;
        s.grains.overlap = 2.0f;
        s.grains.lengthScale = 1.0f;
        s.grains.lengthJitter = 0.2f;
        s.grains.envelope = gss::GrainEnvelope::smooth;
        s.transientProtect = 1.0f;
        s.attackSec = 0.02;
        s.releaseSec = 0.5;
        s.sustain = 1.0f;
        instrument.setSettings (s);
        instrument.setOffline (true);
        // Events into blocks of 256: note-ons and note-offs at their sample within the block.
        struct Event
        {
            int at;
            bool on;
            int midi;
        };
        std::vector<Event> events;
        for (const Note& n : melody)
        {
            events.push_back ({ static_cast<int> (std::lround (n.at * sr)), true, n.midi });
            events.push_back ({ static_cast<int> (std::lround ((n.at + n.length) * sr)), false, n.midi });
        }
        std::vector<float> outL (static_cast<std::size_t> (total + latency), 0.0f), outR (outL.size(), 0.0f);
        const int block = 256;
        for (int at = 0; at < total + latency; at += block)
        {
            const int n = std::min (block, total + latency - at);
            for (const Event& e : events)
                if (e.at >= at && e.at < at + n)
                {
                    if (e.on)
                        instrument.noteOn (e.midi, static_cast<int> (std::lround (gss::midiToScaleSteps (e.midi, rootMidi, key))), 1.0f, e.at - at);
                    else
                        instrument.noteOff (e.midi, e.at - at);
                }
            instrument.render (outL.data() + at, outR.data() + at, n);
        }
        juce::AudioBuffer<float> buffer (2, total);
        double power = 0.0, peak = 0.0;
        for (int i = 0; i < total; ++i)  // the latency taken out
        {
            const float l = outL[static_cast<std::size_t> (i + latency)], r = outR[static_cast<std::size_t> (i + latency)];
            buffer.setSample (0, i, l);
            buffer.setSample (1, i, r);
            power += static_cast<double> (l) * l + static_cast<double> (r) * r;
            peak = std::max ({ peak, static_cast<double> (std::abs (l)), static_cast<double> (std::abs (r)) });
        }
        char name[64];
        std::snprintf (name, sizeof name, "cpp_shape%.1f.wav", static_cast<double> (shape));
        const juce::File file = folder.getChildFile (name);
        file.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (new juce::FileOutputStream (file), sr, 2, 32, {}, 0));  // float: nothing clipped
        if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (buffer, 0, total))
        {
            std::printf ("could not write %s\n", name);
            return 1;
        }
        std::printf ("%s: rms %.1f dBFS, peak %.1f dBFS\n", name, 10.0 * std::log10 (power / (2.0 * total) + 1e-30), 20.0 * std::log10 (peak + 1e-30));
    }
    return 0;
}
