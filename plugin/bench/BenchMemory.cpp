// K8: memory of one slot and of the instrument's voices, measured as the process's private
// bytes before and after each allocation (Windows), next to what the objects count themselves.
//
// Usage: gss_bench_memory <sample.wav> [results.md]
// The sample is looped to 3 minutes so the asset has its full size.

#include "core/asset/SlotAsset.h"
#include "core/engine/Instrument.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#ifdef _WIN32
  #define NOMINMAX
  #include <windows.h>
  #include <psapi.h>
#endif

namespace
{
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
} // namespace

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf ("usage: gss_bench_memory <sample.wav> [results.md]\n");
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

    std::string report = "# K8 memory (generated)\n\n";
    report += "- " + (juce::SystemStats::getCpuModel() + ", " + juce::SystemStats::getOperatingSystemName() + ", "
                      + juce::Time::getCurrentTime().toString (true, true)).toStdString() + "\n";
    char line[512];
    std::snprintf (line, sizeof line, "- Sample rate %d Hz; rings for sprays up to +-%.1f s: %d samples per stream.\n- Private bytes of the process before and after each allocation; the counted column adds up the objects' own buffers.\n\n",
                   sr, gss::Instrument::maxSpraySec, gss::TimeVoice::ringSamplesFor (sr, 8192, 2048, gss::Instrument::maxSpraySec));
    report += line;
    report += "| item | private MB | counted MB |\n|---|---:|---:|\n";
    auto row = [&] (const char* what, double before, double counted) {
        std::snprintf (line, sizeof line, "| %s | %.1f | %.1f |\n", what, privateMb() - before, counted / 1048576.0);
        report += line;
        std::fputs (line, stdout);
        std::fflush (stdout);
    };
    std::printf ("%s", report.c_str());

    double before = privateMb();
    auto asset = std::make_unique<gss::SlotAsset> (gss::buildSlotAsset (channels, 2, total, sr, gss::Key { 9, gss::Mode::major }));
    row ("slot asset, 3 min stereo, 6 layers", before, static_cast<double> (asset->bytes()));

    before = privateMb();
    auto layouts = std::make_unique<gss::TimeBandLayoutTable>();
    layouts->build (sr, asset->fftSize, gss::timeBandSemitones (0.6f));
    row ("band layout table (per instance)", before, static_cast<double> (layouts->bytes()));

    before = privateMb();
    auto instrument = std::make_unique<gss::Instrument>();
    instrument->prepare (*asset, *layouts, nullptr);
    row ("instrument, 4 voice slots (time-domain streams, grains, tiles)", before, static_cast<double> (instrument->bytes()));

    before = privateMb();
    auto set = std::make_unique<gss::TimeVoice>();
    set->prepare (*asset, gss::TimeVoice::ringSamplesFor (sr, asset->fftSize, asset->hop, gss::Instrument::maxSpraySec), layouts.get());
    row ("one more set of layer streams (per voice slot: A/B or a random step)", before, static_cast<double> (set->bytes()));

    before = privateMb();
    auto shortSet = std::make_unique<gss::TimeVoice>();
    shortSet->prepare (*asset, 1 << 16, layouts.get());
    row ("the same with 65536-sample rings (sprays up to about +-0.15 s)", before, static_cast<double> (shortSet->bytes()));

    report += "\nK8 pass line: <= 300 MB per slot.\n";
    if (argc > 2 && ! juce::File (juce::String::fromUTF8 (argv[2])).replaceWithText (report))
        std::printf ("could not write %s\n", argv[2]);
    return 0;
}
