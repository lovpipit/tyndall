// K5 listening comparison: the same phrase (four 8-note chords, then single notes) with three
// note-on behaviours of the time-domain part, for grain shapes 0 and 0.4:
//   A  full cloud from the first sample (what a start-window cache hit or an offline render gives);
//   B  spray opens up: silent until the frames around the playhead are ready, grains first
//      from the playhead, the spray widening to its setting as the rest is computed;
//   C  fade-in: silent until the whole window is ready, then a 20 ms fade-in.
// When things are ready comes from K5's measurement (8-note chord, one thread, caches cold) on
// an assumed 1.4 cores (the audio thread spending 40 % of each block on it plus one helper),
// shared by the notes that start together, less the 256 samples of reported latency.
// Only the time-domain part: no transient stream (K7), no spectral tiles (shape < 0.4 has none).
//
// Usage: gss_render_onsets <sample.wav> <output folder>

#include "core/asset/SlotAsset.h"
#include "core/engine/TimeVoice.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace
{
constexpr int block = 256;            // also the reported latency
constexpr double cores = 1.4;         // assumed: 40 % of the audio thread + one helper thread
constexpr double attackSec = 0.02, releaseSec = 0.5;

struct Note
{
    double on, off;
    int steps;
    bool owner;  // renders the unpitched share (the first note of a chord)
    int together;  // notes starting at the same moment (they share the fill)
};

struct Variant
{
    const char* name;
    char kind;  // 'A' full, 'B' spray opens up, 'C' fade-in
};

std::vector<Note> phrase()
{
    std::vector<Note> notes;
    const int chords[4][8] { { -7, -5, -3, 0, 2, 4, 7, 9 }, { -4, -2, 0, 3, 5, 7, 10, 12 },
                             { -6, -4, -2, 1, 3, 5, 8, 10 }, { -3, -1, 1, 4, 6, 8, 11, 13 } };
    for (int c = 0; c < 4; ++c)
        for (int v = 0; v < 8; ++v)
            notes.push_back ({ 0.5 + 1.8 * c, 0.5 + 1.8 * c + 1.4, chords[c][v], v == 0, 8 });
    const int arpeggio[8] { 0, 2, 4, 7, 9, 11, 14, 11 };
    for (int i = 0; i < 8; ++i)
        notes.push_back ({ 8.0 + 0.3 * i, 8.0 + 0.3 * i + 0.25, arpeggio[i], true, 1 });
    return notes;
}

struct Playing
{
    gss::TimeVoice voice;
    const Note* note = nullptr;
    std::int64_t onSample = 0, offSample = 0;
    double readyFirst = 0.0, readyFull = 0.0;  // seconds after note-on, latency taken off
};

// Renders the phrase; returns interleaved-by-channel output (left then right).
std::vector<float> renderPhrase (const gss::SlotAsset& asset, const gss::TimeBandLayoutTable& layouts, float shape, char kind,
                                 double chordMs, double firstShare, double seconds, std::FILE* log)
{
    const int sr = asset.sampleRate;
    const auto total = static_cast<std::size_t> (seconds * sr);
    std::vector<float> left (total, 0.0f), right (total, 0.0f), tl (block), tr (block);
    std::vector<Playing> pool (20);
    for (auto& p : pool)
        p.voice.prepare (asset, 1 << 16, &layouts);
    const std::vector<Note> notes = phrase();
    gss::GrainSettings g;
    g.shape = shape;
    g.startSec = 6.0;
    g.spraySec = 0.15;
    const double latency = static_cast<double> (block) / sr;
    std::size_t next = 0;
    for (std::size_t at = 0; at < total; at += block)
    {
        const double now = static_cast<double> (at) / sr;
        // Note-ons at this block (each takes a free voice).
        for (; next < notes.size() && notes[next].on <= now + 0.5 / sr; ++next)
        {
            const Note& n = notes[next];
            Playing* slot = nullptr;
            for (auto& p : pool)
                if (p.note == nullptr)
                {
                    slot = &p;
                    break;
                }
            if (slot == nullptr)
                continue;
            gss::LayerStreamSettings stream;
            stream.steps = n.steps;
            stream.withStatic = n.owner;
            slot->voice.start (g, stream, 1000u + next);
            slot->note = &n;
            slot->onSample = static_cast<std::int64_t> (at);
            slot->offSample = static_cast<std::int64_t> (std::llround (n.off * sr));
            const double fill = chordMs / 1000.0 * n.together / 8.0 / cores;
            slot->readyFull = std::max (0.0, fill - latency);
            slot->readyFirst = std::max (0.0, fill * firstShare - latency);
            if (kind == 'B')
                slot->voice.grains().setSpray (0.0);
            if (log != nullptr && (n.together == 1 || n.owner))
                std::fprintf (log, "  %.2f s 按下 %d 个音：播放头附近 %.1f ms 后可出声，整段 %.1f ms 后算完（已扣掉 %.1f ms 延迟）\n", n.on, n.together,
                              slot->readyFirst * 1000.0, slot->readyFull * 1000.0, latency * 1000.0);
        }
        for (auto& p : pool)
        {
            if (p.note == nullptr)
                continue;
            const double t = static_cast<double> (static_cast<std::int64_t> (at) - p.onSample) / sr;
            if (kind == 'B')
            {
                // The spray opens as the window fills (linear from the playhead's frames to all).
                const double span = std::max (1e-6, p.readyFull - p.readyFirst);
                p.voice.grains().setSpray (g.spraySec * std::clamp ((t - p.readyFirst) / span, 0.0, 1.0));
            }
            std::fill (tl.begin(), tl.end(), 0.0f);
            std::fill (tr.begin(), tr.end(), 0.0f);
            const int count = static_cast<int> (std::min<std::size_t> (block, total - at));
            p.voice.render (tl.data(), tr.data(), count);
            bool finished = false;
            for (int i = 0; i < count; ++i)
            {
                const std::int64_t s = static_cast<std::int64_t> (at) + i;
                const double since = static_cast<double> (s - p.onSample) / sr;
                // Voice envelope: attack, sustain, linear release after note-off.
                double env = std::min (1.0, since / attackSec);
                if (s >= p.offSample)
                {
                    const double r = static_cast<double> (s - p.offSample) / sr;
                    env *= std::max (0.0, 1.0 - r / releaseSec);
                    finished = finished || r >= releaseSec;
                }
                // Onset: nothing before the source is ready, then a short ramp.
                double onset = 1.0;
                if (kind == 'B')
                    onset = std::clamp ((since - p.readyFirst) / 0.005, 0.0, 1.0);
                else if (kind == 'C')
                    onset = std::clamp ((since - p.readyFull) / 0.020, 0.0, 1.0);
                const auto gain = static_cast<float> (env * onset);
                left[static_cast<std::size_t> (s)] += tl[static_cast<std::size_t> (i)] * gain;
                right[static_cast<std::size_t> (s)] += tr[static_cast<std::size_t> (i)] * gain;
            }
            if (finished)
                p.note = nullptr;
        }
    }
    left.insert (left.end(), right.begin(), right.end());
    return left;
}

bool writeWav (const juce::File& file, const std::vector<float>& lr, int sr, float gain)
{
    const auto n = static_cast<int> (lr.size() / 2);
    juce::AudioBuffer<float> buffer (2, n);
    for (int i = 0; i < n; ++i)
    {
        buffer.setSample (0, i, lr[static_cast<std::size_t> (i)] * gain);
        buffer.setSample (1, i, lr[static_cast<std::size_t> (n + i)] * gain);
    }
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (new juce::FileOutputStream (file), sr, 2, 24, {}, 0));
    return writer != nullptr && writer->writeFromAudioSampleBuffer (buffer, 0, n);
}
} // namespace

int main (int argc, char** argv)
{
    if (argc < 3)
    {
        std::printf ("usage: gss_render_onsets <sample.wav> <output folder>\n");
        return 1;
    }
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (juce::File (juce::String::fromUTF8 (argv[1]))));
    if (reader == nullptr)
    {
        std::printf ("cannot read %s\n", argv[1]);
        return 1;
    }
    const int sr = static_cast<int> (reader->sampleRate);
    const int length = static_cast<int> (reader->lengthInSamples);
    juce::AudioBuffer<float> source (2, length);
    reader->read (&source, 0, length, 0, true, reader->numChannels > 1);
    const float* channels[2] = { source.getReadPointer (0), source.getReadPointer (1) };
    const gss::SlotAsset asset = gss::buildSlotAsset (channels, 2, length, sr, gss::Key { 9, gss::Mode::major });
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    const juce::File folder (juce::String::fromUTF8 (argv[2]));
    folder.createDirectory();

    struct Shape
    {
        float shape;
        double chordMs;  // K5: 8-note chord, one thread, caches cold (bench/results/K5_noteon.md)
        const char* label;
    };
    const Shape shapes[] { { 0.0f, 20.98, "0" }, { 0.4f, 111.43, "0.4" } };
    const Variant variants[] { { "A_完整颗粒云", 'A' }, { "B_散布由窄变宽", 'B' }, { "C_淡入", 'C' } };
    const double seconds = 11.2;
    std::FILE* log = std::fopen (folder.getChildFile ("说明.txt").getFullPathName().toRawUTF8(), "w");
    for (const Shape& s : shapes)
    {
        // Share of the window that the frames around the playhead make up: the frames needed at
        // spray 0 against those at the full spray.
        gss::TimeVoice probe;
        probe.prepare (asset, 1 << 16, &layouts);
        gss::GrainSettings g;
        g.shape = s.shape;
        g.startSec = 6.0;
        int full = 0, narrow = 0;
        g.spraySec = 0.15;
        probe.start (g, {}, 1);
        for (int k = 0; k < asset.numLayers; ++k)
            full += probe.framesToFill (k, block);
        g.spraySec = 0.0;
        probe.start (g, {}, 1);
        for (int k = 0; k < asset.numLayers; ++k)
            narrow += probe.framesToFill (k, block);
        const double share = static_cast<double> (narrow) / full;
        if (log != nullptr)
            std::fprintf (log, "颗粒形状 %s：一个音要先算 %.1f 帧 / 层，其中播放头附近 %.1f 帧（%.0f%%）\n", s.label, full / 6.0, narrow / 6.0, 100.0 * share);

        std::vector<std::vector<float>> outs;
        float peak = 0.0f;
        for (const Variant& v : variants)
        {
            outs.push_back (renderPhrase (asset, layouts, s.shape, v.kind, s.chordMs, share, seconds, v.kind == 'B' ? log : nullptr));
            for (float x : outs.back())
                peak = std::max (peak, std::abs (x));
        }
        const float gain = peak > 0.0f ? 0.89f / peak : 1.0f;  // -1 dBFS, the same for all three
        for (std::size_t i = 0; i < outs.size(); ++i)
        {
            const juce::File file = folder.getChildFile (juce::String::fromUTF8 ((std::string ("K5_形状") + s.label + "_" + variants[i].name + ".wav").c_str()));
            if (! writeWav (file, outs[i], sr, gain))
                std::printf ("could not write %s\n", file.getFullPathName().toRawUTF8());
            else
                std::printf ("wrote %s\n", file.getFullPathName().toRawUTF8());
        }
    }
    if (log != nullptr)
        std::fclose (log);
    return 0;
}
