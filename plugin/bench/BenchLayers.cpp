// K3: LayerStream cost per voice frame (6 layer streams, one source frame each at speed 1),
// plus the asset's build time with the pitched-share pass.
//
// Usage: gss_bench_layers <sample.wav> [results.md]
// The sample is looped to 3 minutes so the asset has its full size.

#include "core/asset/SlotAsset.h"
#include "core/engine/LayerStream.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;

std::string fmt (const char* f, double a, double b = 0, double c = 0, double d = 0, double e = 0)
{
    char buf[256];
    std::snprintf (buf, sizeof buf, f, a, b, c, d, e);
    return buf;
}

struct Case
{
    const char* name;
    int steps;
    float strength;
    bool withStatic;
    int framesPerVoiceFrame;  // playhead speed
    bool modulate;            // snap strength changes every frame
};

struct Timing
{
    double median, p99;
};

Timing measure (std::vector<gss::LayerStream>& streams, const Case& c, int firstFrame)
{
    gss::LayerStreamSettings s;
    s.steps = c.steps;
    s.snapStrength = c.strength;
    s.withStatic = c.withStatic;
    for (auto& stream : streams)
        stream.start (s, firstFrame);
    std::vector<double> times;
    for (int f = 0; f < 300; ++f)
    {
        if (c.modulate)
            for (auto& stream : streams)
                stream.setSnapStrength (0.5f + 0.5f * std::sin (0.3f * static_cast<float> (f)));
        const auto a = Clock::now();
        for (int k = 0; k < c.framesPerVoiceFrame; ++k)
            for (auto& stream : streams)
                stream.renderFrame();
        const auto b = Clock::now();
        if (f >= 20)
            times.push_back (std::chrono::duration<double, std::micro> (b - a).count());
    }
    std::sort (times.begin(), times.end());
    return { times[times.size() / 2], times[static_cast<std::size_t> (0.99 * static_cast<double> (times.size() - 1))] };
}
} // namespace

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf ("usage: gss_bench_layers <sample.wav> [results.md]\n");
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
    const int srcLen = static_cast<int> (reader->lengthInSamples);
    juce::AudioBuffer<float> source (2, srcLen);
    reader->read (&source, 0, srcLen, 0, true, reader->numChannels > 1);
    const int total = sr * 180;
    std::vector<float> left (static_cast<std::size_t> (total)), right (left.size());
    for (int i = 0; i < total; ++i)
    {
        left[static_cast<std::size_t> (i)] = source.getSample (0, i % srcLen);
        right[static_cast<std::size_t> (i)] = source.getSample (1, i % srcLen);
    }
    const float* channels[2] = { left.data(), right.data() };
    const gss::Key key { 9, gss::Mode::major };

    const auto t0 = Clock::now();
    const gss::SlotAsset asset = gss::buildSlotAsset (channels, 2, total, sr, key);
    const double buildSeconds = std::chrono::duration<double> (Clock::now() - t0).count();

    const int ringSamples = 1 << 16;
    std::string report = "# K3 LayerStream (1 voice = 6 layer streams, generated)\n\n";
    report += "- " + (juce::SystemStats::getCpuModel() + ", " + juce::String (juce::SystemStats::getNumPhysicalCpus())
                      + " cores, " + juce::SystemStats::getOperatingSystemName() + ", "
                      + juce::Time::getCurrentTime().toString (true, true)).toStdString() + "\n";
    report += "- Source looped to 180 s at " + std::to_string (sr) + " Hz; asset "
            + fmt ("%.0f MB", asset.bytes() / 1048576.0) + ", built in " + fmt ("%.1f s", buildSeconds)
            + " (STFT, regions with frame-to-frame matches, pitched share, stand-in NMF; one thread)\n";
    report += "- Ring per stream " + std::to_string (ringSamples) + " samples x 2 channels; one voice holds "
            + fmt ("%.1f MB", 6.0 * 2.0 * ringSamples * 4.0 / 1048576.0) + " of rings\n\n";
    report += "| case | median us / voice frame | p99 | us per layer frame |\n|---|---:|---:|---:|\n";
    std::printf ("%s", report.c_str());

    std::vector<gss::LayerStream> streams (6);
    for (int k = 0; k < 6; ++k)
        streams[static_cast<std::size_t> (k)].prepare (asset, k, ringSamples);
    const int firstFrame = static_cast<int> (20.0 * sr / asset.hop);
    const Case cases[] = { { "+2 steps, snap 1, with static", 2, 1.0f, true, 1, false },
                           { "unmoved (0 steps, snap 0)", 0, 0.0f, true, 1, false },
                           { "+2 steps, snap 1, without static", 2, 1.0f, false, 1, false },
                           { "+2 steps, snap LFO every frame", 2, 0.5f, true, 1, true },
                           { "+2 steps, snap 1, speed 2x", 2, 1.0f, true, 2, false } };
    for (const Case& c : cases)
    {
        const Timing t = measure (streams, c, firstFrame);
        const std::string row = std::string ("| ") + c.name + fmt (" | %.0f | %.0f | %.1f |\n", t.median, t.p99,
                                                                    t.median / (6.0 * c.framesPerVoiceFrame));
        report += row;
        std::fputs (row.c_str(), stdout);
        std::fflush (stdout);
    }

    // Noise-like material: about as many regions per frame as a spectrum can have.
    {
        const int noiseLength = sr * 60;
        std::vector<float> nl (static_cast<std::size_t> (noiseLength)), nr (nl.size());
        std::uint32_t state = 12345u;
        auto next = [&state] { state = state * 1664525u + 1013904223u; return static_cast<float> (state >> 8) / 16777216.0f - 0.5f; };
        for (std::size_t i = 0; i < nl.size(); ++i)
        {
            nl[i] = 0.5f * next();
            nr[i] = 0.5f * next();
        }
        const float* noiseChannels[2] = { nl.data(), nr.data() };
        const gss::SlotAsset noise = gss::buildSlotAsset (noiseChannels, 2, noiseLength, sr, key);
        std::vector<gss::LayerStream> noiseStreams (6);
        for (int k = 0; k < 6; ++k)
            noiseStreams[static_cast<std::size_t> (k)].prepare (noise, k, ringSamples);
        const Timing t = measure (noiseStreams, cases[0], firstFrame);
        const std::string row = fmt ("| white noise (%.0f regions per frame), +2 steps, snap 1 | %.0f | %.0f | %.1f |\n",
                                     static_cast<double> (noise.regionLo.size()) / noise.numFrames, t.median, t.p99, t.median / 6.0);
        report += row;
        std::fputs (row.c_str(), stdout);
    }
    report += "\nK3 pass line: 300 us per voice frame on the reference machine, i.e. about 175 us here "
              "(this desktop is about 1.7x faster per core).\n";
    if (argc > 2 && ! juce::File (juce::String::fromUTF8 (argv[2])).replaceWithText (report))
        std::printf ("could not write %s\n", argv[2]);
    return 0;
}
