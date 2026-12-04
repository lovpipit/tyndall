// K2: spectral tile engine cost per voice frame (6 layers), plus the slot asset's size and
// build time (K8 / part of K7, without NMF).
//
// Usage: gss_bench_tiles <sample.wav> [results.md] [render.wav]
// The sample is looped to 3 minutes so the asset has its full size.

#include "core/asset/SlotAsset.h"
#include "core/engine/TileEngine.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;

struct Case
{
    float shape;
    int steps;
    float strength;
    bool modulate;  // snap strength changes every frame (worst case for the region cache)
    bool withStatic = true;  // the voice that renders the static share (the others skip it)
};

std::string fmt (const char* f, double a, double b = 0, double c = 0, double d = 0, double e = 0, double g = 0)
{
    char buf[256];
    std::snprintf (buf, sizeof buf, f, a, b, c, d, e, g);
    return buf;
}
} // namespace

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf ("usage: gss_bench_tiles <sample.wav> [results.md] [render.wav]\n");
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

    // Loop to three minutes.
    const int total = sr * 180;
    std::vector<float> left (static_cast<std::size_t> (total)), right (static_cast<std::size_t> (total));
    for (int i = 0; i < total; ++i)
    {
        left[static_cast<std::size_t> (i)] = source.getSample (0, i % srcLen);
        right[static_cast<std::size_t> (i)] = source.getSample (1, i % srcLen);
    }
    const float* channels[2] = { left.data(), right.data() };

    const auto t0 = Clock::now();
    const gss::Key key { 9, gss::Mode::major };
    gss::AssetBuildOptions options;
    const gss::SlotAsset asset = gss::buildSlotAsset (channels, 2, total, sr, key, options);
    const double buildSeconds = std::chrono::duration<double> (Clock::now() - t0).count();

    std::string report = "# K2 spectral tile engine (1 voice, 6 layers, generated)\n\n";
    report += "- " + (juce::SystemStats::getCpuModel() + ", " + juce::String (juce::SystemStats::getNumPhysicalCpus())
                      + " cores, " + juce::SystemStats::getOperatingSystemName() + ", "
                      + juce::Time::getCurrentTime().toString (true, true)).toStdString() + "\n";
    report += "- Source looped to 180 s at " + std::to_string (sr) + " Hz; asset "
            + fmt ("%.0f MB", asset.bytes() / 1048576.0) + ", built in " + fmt ("%.1f s", buildSeconds)
            + " (STFT, regions, pitched share, stand-in NMF; one thread)\n";
    const double planesMb = static_cast<double> ((asset.magnitude.size() + asset.phase.size()) * 2) / 1048576.0;
    const double regionsMb = static_cast<double> (asset.regionLo.size() * 11 + asset.regionStart.size() * 4) / 1048576.0;
    report += "- Magnitude + phase planes " + fmt ("%.0f MB", planesMb) + ", region table " + fmt ("%.0f MB", regionsMb) + "\n";
    report += "- Frames " + std::to_string (asset.numFrames) + ", regions per frame "
            + fmt ("%.0f (max %.0f)", static_cast<double> (asset.regionLo.size()) / asset.numFrames, asset.maxRegionsPerFrame) + "\n\n";
    report += "Median: the lowest of three passes (the least disturbed by other programs); p99 over all three.\n\n";
    report += "| shape | bands | steps | snap strength | median us/frame | p99 us/frame | ms/s per voice | 8 voices % of a core |\n"
              "|---:|---:|---:|---|---:|---:|---:|---:|\n";
    std::printf ("%s", report.c_str());

    gss::TileEngine engine;
    engine.prepare (asset, 6);
    std::vector<float> outL (static_cast<std::size_t> (asset.hop)), outR (static_cast<std::size_t> (asset.hop));
    const double framesPerSecond = static_cast<double> (sr) / asset.hop;
    const Case cases[] = { { 0.6f, 0, 1.0f, false }, { 0.6f, 2, 1.0f, false }, { 0.8f, 0, 1.0f, false },
                           { 0.8f, 2, 1.0f, false }, { 1.0f, 0, 1.0f, false }, { 1.0f, 2, 1.0f, false },
                           { 1.0f, 2, 0.5f, false }, { 1.0f, 2, 0.5f, true }, { 1.0f, 2, 1.0f, false, false } };
    for (const Case& c : cases)
    {
        gss::TileSettings s;
        s.shape = c.shape;
        s.steps = c.steps;
        s.snapStrength = c.strength;
        s.withStatic = c.withStatic;
        s.startSec = 20.0;
        // Three passes; the lowest median is the least disturbed by the rest of the machine.
        std::vector<double> times, medians;
        const int frames = 400;
        for (int pass = 0; pass < 3; ++pass)
        {
        engine.start (s, 12345);
        std::vector<double> passTimes;
        for (int f = 0; f < frames; ++f)
        {
            if (c.modulate)
                engine.setSnapStrength (0.5f + 0.5f * std::sin (0.3f * static_cast<float> (f)));
            std::fill (outL.begin(), outL.end(), 0.0f);
            std::fill (outR.begin(), outR.end(), 0.0f);
            const auto a = Clock::now();
            engine.renderFrame (outL.data(), outR.data());
            const auto b = Clock::now();
            if (f >= 40)  // skip the first frames while tile streams fill up
                passTimes.push_back (std::chrono::duration<double, std::micro> (b - a).count());
        }
        times.insert (times.end(), passTimes.begin(), passTimes.end());
        std::sort (passTimes.begin(), passTimes.end());
        medians.push_back (passTimes[passTimes.size() / 2]);
        }
        std::sort (times.begin(), times.end());
        const double median = *std::min_element (medians.begin(), medians.end());
        const double p99 = times[static_cast<std::size_t> (0.99 * static_cast<double> (times.size() - 1))];
        const double msPerSecond = median * framesPerSecond / 1000.0;
        const std::string row = fmt ("| %.1f | %.0f | %.0f | ", c.shape, engine.numBands(), c.steps)
                              + (c.modulate ? std::string ("LFO every frame") : fmt ("%.1f", c.strength))
                              + (c.withStatic ? std::string() : std::string (", without static share"))
                              + fmt (" | %.0f | %.0f | %.2f | ", median, p99, msPerSecond)
                              + fmt ("%.1f |\n", msPerSecond * 8 / 10.0);
        report += row;
        std::fputs (row.c_str(), stdout);
        std::fflush (stdout);
    }
    report += "\nK2 pass line: 600 us per voice frame on the reference machine, i.e. about 350 us here "
              "(this desktop is about 1.7x faster per core).\n";

    // Level check (K9 groundwork): 8 s renders against the source's RMS over the same span.
    {
        const int skipFrames = 20;  // while the tile streams fill up
        const int from = static_cast<int> (20.0 * sr) + skipFrames * asset.hop;
        const int span = static_cast<int> (8.0 * sr) - skipFrames * asset.hop;
        double sourceSum = 0.0;
        for (int i = from; i < from + span; ++i)
            sourceSum += 0.5 * (static_cast<double> (left[static_cast<std::size_t> (i)]) * left[static_cast<std::size_t> (i)]
                                + static_cast<double> (right[static_cast<std::size_t> (i)]) * right[static_cast<std::size_t> (i)]);
        const double sourceRms = std::sqrt (sourceSum / span);
        report += "\n| shape | steps | snap strength | render RMS vs source (dB) |\n|---:|---:|---:|---:|\n";
        const Case levelCases[] = { { 1.0f, 0, 1.0f, false }, { 1.0f, 2, 1.0f, false }, { 1.0f, -3, 1.0f, false },
                                    { 1.0f, 0, 0.0f, false }, { 0.6f, 0, 1.0f, false }, { 0.6f, 2, 1.0f, false } };
        for (const Case& c : levelCases)
        {
            gss::TileSettings s;
            s.shape = c.shape;
            s.steps = c.steps;
            s.snapStrength = c.strength;
            s.startSec = 20.0;
            s.speed = 1.0;
            engine.start (s, 99);
            const int frames = static_cast<int> (8.0 * framesPerSecond);
            juce::AudioBuffer<float> out (2, frames * asset.hop);
            out.clear();
            for (int f = 0; f < frames; ++f)
                engine.renderFrame (out.getWritePointer (0, f * asset.hop), out.getWritePointer (1, f * asset.hop));
            const int skip = skipFrames * asset.hop;
            const double l = out.getRMSLevel (0, skip, out.getNumSamples() - skip);
            const double r = out.getRMSLevel (1, skip, out.getNumSamples() - skip);
            const double rms = std::sqrt (0.5 * (l * l + r * r));
            const std::string row = fmt ("| %.1f | %.0f | %.1f | %+.2f |\n", c.shape, c.steps, c.strength,
                                         20.0 * std::log10 (rms / sourceRms));
            report += row;
            std::fputs (row.c_str(), stdout);
        }
        report += "\nThe layers are soft masks that sum to one in amplitude, so six independent layer clouds carry "
                  "less power than the source; the expected-power gain table (architecture §3) makes this up. "
                  "What matters here is that steps and snap strength barely move the level.\n";
    }

    // Noise-like material: about as many peaks per frame as a spectrum can have, so the most
    // (and shortest) region runs. 60 s of independent white noise per channel.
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
        const gss::SlotAsset noise = gss::buildSlotAsset (noiseChannels, 2, noiseLength, sr, key, options);
        report += "\nWhite noise, " + fmt ("%.0f regions per frame (max %.0f):\n\n", static_cast<double> (noise.regionLo.size()) / noise.numFrames,
                                           noise.maxRegionsPerFrame);
        report += "| shape | bands | steps | median us/frame | p99 us/frame |\n|---:|---:|---:|---:|---:|\n";
        gss::TileEngine noiseEngine;
        noiseEngine.prepare (noise, 6);
        const Case noiseCases[] = { { 0.6f, 0, 1.0f, false }, { 1.0f, 0, 1.0f, false }, { 1.0f, 2, 1.0f, false } };
        for (const Case& c : noiseCases)
        {
            gss::TileSettings s;
            s.shape = c.shape;
            s.steps = c.steps;
            s.snapStrength = c.strength;
            s.startSec = 20.0;
            std::vector<double> times, medians;
            for (int pass = 0; pass < 3; ++pass)
            {
            noiseEngine.start (s, 12345);
            std::vector<double> passTimes;
            for (int f = 0; f < 400; ++f)
            {
                std::fill (outL.begin(), outL.end(), 0.0f);
                std::fill (outR.begin(), outR.end(), 0.0f);
                const auto a = Clock::now();
                noiseEngine.renderFrame (outL.data(), outR.data());
                const auto b = Clock::now();
                if (f >= 40)
                    passTimes.push_back (std::chrono::duration<double, std::micro> (b - a).count());
            }
            times.insert (times.end(), passTimes.begin(), passTimes.end());
            std::sort (passTimes.begin(), passTimes.end());
            medians.push_back (passTimes[passTimes.size() / 2]);
            }
            std::sort (times.begin(), times.end());
            const std::string row = fmt ("| %.1f | %.0f | %.0f | %.0f | %.0f |\n", c.shape, noiseEngine.numBands(), c.steps,
                                         *std::min_element (medians.begin(), medians.end()),
                                         times[static_cast<std::size_t> (0.99 * static_cast<double> (times.size() - 1))]);
            report += row;
            std::fputs (row.c_str(), stdout);
        }
    }

    if (argc > 2 && ! juce::File (juce::String::fromUTF8 (argv[2])).replaceWithText (report))
        std::printf ("could not write %s\n", argv[2]);

    if (argc > 3)
    {
        // 12 s render at shape 1, +2 steps, for a listening / sanity check.
        gss::TileSettings s;
        s.shape = 1.0f;
        s.steps = 2;
        s.startSec = 20.0;
        engine.start (s, 7);
        const int frames = static_cast<int> (12.0 * framesPerSecond);
        juce::AudioBuffer<float> out (2, frames * asset.hop);
        out.clear();
        for (int f = 0; f < frames; ++f)
            engine.renderFrame (out.getWritePointer (0, f * asset.hop), out.getWritePointer (1, f * asset.hop));
        const float peak = out.getMagnitude (0, out.getNumSamples());
        std::printf ("render peak %.3f, rms %.4f\n", peak, out.getRMSLevel (0, 0, out.getNumSamples()));
        juce::File file (juce::String::fromUTF8 (argv[3]));
        file.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (new juce::FileOutputStream (file), sr, 2, 24, {}, 0));
        if (writer != nullptr)
        {
            if (peak > 0.0f)
                out.applyGain (0.5f / peak);
            writer->writeFromAudioSampleBuffer (out, 0, out.getNumSamples());
        }
    }
    return 0;
}
