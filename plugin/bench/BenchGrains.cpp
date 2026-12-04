// K4: time-domain grain engine cost per voice (6 layers), separately from the layer streams it
// reads (K3), in ms of CPU per second of output.
//
// Usage: gss_bench_grains <sample.wav> [results.md]
// The sample is looped to 3 minutes so the asset has its full size.

#include "core/asset/SlotAsset.h"
#include "core/engine/GrainEngine.h"
#include "core/engine/LayerStream.h"
#include "core/engine/TimeBands.h"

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

struct Case
{
    const char* name;
    gss::GrainSettings settings;
};

struct Result
{
    double grainMsPerSecond = 0.0, streamMsPerSecond = 0.0, worstBlockUs = 0.0;
    double meanGrains = 0.0;
    int bands = 1;
    double ringMegabytes = 0.0;
};

Result measure (const gss::SlotAsset& asset, const gss::GrainSettings& settings, double seconds)
{
    const int numLayers = asset.numLayers;
    // Sub-bands for shapes above 0: one grain stream per layer and band.
    gss::TimeBandLayout layout;
    layout.build (asset.sampleRate, asset.fftSize, gss::timeBandSemitones (settings.shape));
    const int numBands = static_cast<int> (layout.bands.size());
    std::vector<gss::LayerStream> streams (static_cast<std::size_t> (numLayers));
    std::vector<gss::GrainSource> sources (static_cast<std::size_t> (numLayers * numBands));
    gss::GrainEngine engine;
    engine.prepare (asset.sampleRate, numLayers * numBands);
    engine.start (settings, 77, numLayers * numBands);
    gss::LayerStreamSettings stream;
    stream.steps = 2;
    const int ring = 1 << 16;
    for (int k = 0; k < numLayers; ++k)
    {
        auto& st = streams[static_cast<std::size_t> (k)];
        st.prepare (asset, k, ring, gss::timeBandSemitones (0.6f));
        st.start (stream, static_cast<int> (std::floor ((engine.earliestSourceSecond (k * numBands) - 0.1) * asset.sampleRate / asset.hop)) - 2,
                  numBands > 1 ? &layout : nullptr);
    }
    double ringFloats = 0.0;
    for (const auto& band : layout.bands)
        ringFloats += 2.0 * ring * band.fftSize / asset.fftSize;
    const int block = 512;
    const int total = static_cast<int> (seconds * asset.sampleRate);
    std::vector<float> left (static_cast<std::size_t> (block)), right (left.size());
    double grainTime = 0.0, streamTime = 0.0, worst = 0.0, grainsSum = 0.0;
    int blocks = 0;
    for (int done = 0; done < total; done += block)
    {
        const auto a = Clock::now();
        for (int k = 0; k < numLayers; ++k)
        {
            auto& st = streams[static_cast<std::size_t> (k)];
            const double needed = engine.latestSourceSecond (k * numBands, block / static_cast<double> (asset.sampleRate)) * asset.sampleRate + 8;
            while (static_cast<double> (st.readyEnd()) < needed)
                st.renderFrame();
            for (int b = 0; b < numBands; ++b)
                sources[static_cast<std::size_t> (k * numBands + b)] = st.grainSource (b);
        }
        const auto b = Clock::now();
        std::fill (left.begin(), left.end(), 0.0f);
        std::fill (right.begin(), right.end(), 0.0f);
        engine.render (sources.data(), left.data(), right.data(), block);
        const auto c = Clock::now();
        const double g = std::chrono::duration<double, std::micro> (c - b).count();
        if (done >= asset.sampleRate)  // after the first second
        {
            streamTime += std::chrono::duration<double, std::micro> (b - a).count();
            grainTime += g;
            worst = std::max (worst, g);
            grainsSum += engine.activeGrains();
            ++blocks;
        }
    }
    const double measuredSeconds = static_cast<double> (blocks) * block / asset.sampleRate;
    return { grainTime / 1000.0 / measuredSeconds, streamTime / 1000.0 / measuredSeconds, worst, grainsSum / blocks, numBands,
             numLayers * ringFloats * 4.0 / 1048576.0 };
}
} // namespace

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf ("usage: gss_bench_grains <sample.wav> [results.md]\n");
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
    const gss::SlotAsset asset = gss::buildSlotAsset (channels, 2, total, sr, gss::Key { 9, gss::Mode::major });

    std::string report = "# K4 time-domain grains (1 voice, 6 layers, generated)\n\n";
    report += "- " + (juce::SystemStats::getCpuModel() + ", " + juce::String (juce::SystemStats::getNumPhysicalCpus())
                      + " cores, " + juce::SystemStats::getOperatingSystemName() + ", "
                      + juce::Time::getCurrentTime().toString (true, true)).toStdString() + "\n";
    report += "- 10 s of output in 512-sample blocks per case; the layer streams (+2 steps) are rendered ahead as the grains need.\n"
              "- Shapes above 0 split each layer into sub-bands (decimated band streams), one grain stream per layer and band;\n"
              "  rings of 65536 samples per stream (about 1.5 s back), the bands' rings at their own rates.\n\n";
    report += "| case | bands | grains ms/s | layer streams ms/s | worst grain block us | grains sounding | rings per voice MB |\n"
              "|---|---:|---:|---:|---:|---:|---:|\n";
    std::printf ("%s", report.c_str());

    gss::GrainSettings base;
    base.startSec = 20.0;
    Case cases[8] = { { "shape 0 (30 ms), overlap 2", base }, { "shape 0, overlap 4", base }, { "shape 0, octaves + reverse + random", base },
                      { "shape 0, speed 2x", base }, { "shape 0.2 (58 ms)", base }, { "shape 0.4 (112 ms)", base },
                      { "shape 0.5 (155 ms)", base }, { "shape 0.6 (216 ms)", base } };
    cases[1].settings.overlap = 4.0f;
    cases[2].settings.octaveProbability = 0.3f;
    cases[2].settings.reverseProbability = 0.3f;
    cases[2].settings.volumeRandomDb = 6.0f;
    cases[2].settings.balanceRandom = 0.5f;
    cases[2].settings.skewRandom = 0.5f;
    cases[3].settings.speed = 2.0;
    cases[4].settings.shape = 0.2f;
    cases[5].settings.shape = 0.4f;
    cases[6].settings.shape = 0.5f;
    cases[7].settings.shape = 0.6f;
    for (const Case& c : cases)
    {
        const Result r = measure (asset, c.settings, 10.0);
        char line[256];
        std::snprintf (line, sizeof line, "| %s | %d | %.2f | %.2f | %.0f | %.1f | %.1f |\n", c.name, r.bands, r.grainMsPerSecond,
                       r.streamMsPerSecond, r.worstBlockUs, r.meanGrains, r.ringMegabytes);
        report += line;
        std::fputs (line, stdout);
        std::fflush (stdout);
    }
    report += "\nK4 pass line: grains <= 15 ms/s per voice on the reference machine (about 9 ms/s here).\n";
    if (argc > 2 && ! juce::File (juce::String::fromUTF8 (argv[2])).replaceWithText (report))
        std::printf ("could not write %s\n", argv[2]);
    return 0;
}
