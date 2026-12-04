// K7: load-time analysis of a 3-minute sample (transient split, STFT, region table, pitched
// share, KL-NMF with 200 iterations, fold), per stage and per thread count, with the peak of
// the process's private bytes during the build above what it held before (Windows; sampled
// every millisecond by a second thread and cross-checked with the OS's own peak).
//
// Usage: gss_bench_analysis <sample.wav> [results.md]
// The sample is looped to 3 minutes.

#include "core/asset/SlotAsset.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
  #define NOMINMAX
  #include <windows.h>
  #include <psapi.h>
#endif

namespace
{
struct MemoryNow
{
    double privateMb = 0.0, peakMb = 0.0;
};

MemoryNow memoryNow()
{
    MemoryNow now;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX counters {};
    GetProcessMemoryInfo (GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*> (&counters), sizeof counters);
    now.privateMb = static_cast<double> (counters.PrivateUsage) / 1048576.0;
    now.peakMb = static_cast<double> (counters.PeakPagefileUsage) / 1048576.0;
#endif
    return now;
}

struct Run
{
    gss::AssetBuildTimes times;
    double peakExtraMb = 0.0, osPeakExtraMb = 0.0, assetMb = 0.0;
};

Run build (const float* const* channels, int total, int sr, const gss::AssetBuildOptions& options)
{
    Run run;
    const MemoryNow before = memoryNow();
    std::atomic<bool> done { false };
    std::atomic<double> highest { before.privateMb };
    std::thread sampler ([&] {
        while (! done.load())
        {
            const double now = memoryNow().privateMb;
            if (now > highest.load())
                highest.store (now);
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        }
    });
    {
        const gss::SlotAsset asset = gss::buildSlotAsset (channels, 2, total, sr, gss::Key { 9, gss::Mode::major }, options, &run.times);
        run.assetMb = static_cast<double> (asset.bytes()) / 1048576.0;
        done.store (true);
        sampler.join();
        const MemoryNow after = memoryNow();
        run.peakExtraMb = std::max (highest.load(), after.privateMb) - before.privateMb;
        // The OS's peak only shows this build if it went above everything before it.
        run.osPeakExtraMb = after.peakMb > before.peakMb ? after.peakMb - before.privateMb : -1.0;
    }
    return run;
}
} // namespace

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf ("usage: gss_bench_analysis <sample.wav> [results.md]\n");
        return 1;
    }
    std::vector<float> left, right;
    int sr = 0;
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (juce::File (juce::String::fromUTF8 (argv[1]))));
        if (reader == nullptr)
        {
            std::printf ("cannot read %s\n", argv[1]);
            return 1;
        }
        sr = static_cast<int> (reader->sampleRate);
        const int srcLen = static_cast<int> (reader->lengthInSamples);
        if (srcLen <= 0)
        {
            std::printf ("%s is empty\n", argv[1]);
            return 1;
        }
        juce::AudioBuffer<float> source (2, srcLen);
        reader->read (&source, 0, srcLen, 0, true, reader->numChannels > 1);
        const int total = sr * 180;
        left.resize (static_cast<std::size_t> (total));
        right.resize (left.size());
        for (int i = 0; i < total; ++i)
        {
            left[static_cast<std::size_t> (i)] = source.getSample (0, i % srcLen);
            right[static_cast<std::size_t> (i)] = source.getSample (1, i % srcLen);
        }
    }
    const int total = static_cast<int> (left.size());
    const float* channels[2] = { left.data(), right.data() };

    std::string report = "# K7 analysis time and memory (generated)\n\n";
    report += "- " + (juce::SystemStats::getCpuModel() + ", " + juce::String (juce::SystemStats::getNumCpus()) + " logical CPUs, "
                      + juce::SystemStats::getOperatingSystemName() + ", " + juce::Time::getCurrentTime().toString (true, true)).toStdString() + "\n";
    char line[768];
    std::snprintf (line, sizeof line,
                   "- 3 minutes of stereo at %d Hz (the sample looped). Full build: transient split (2048 / 512), STFT 8192 / 2048 of the rest,"
                   " region table, pitched share, KL-NMF (6 layers, 200 iterations), fold. Times in seconds; 4 threads is the median of 3 runs.\n"
                   "- Extra peak: the process's private bytes during the build above what it held before (sampled every ms;"
                   " the OS's own peak in brackets where it shows), including the finished asset.\n\n",
                   sr);
    report += line;
    report += "| threads | transients | STFT | regions | pitched share | NMF | fold | total | extra peak MB | asset MB |\n"
              "|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|\n";
    std::printf ("%s", report.c_str());
    auto row = [&] (const char* label, const Run& r) {
        char peak[64];
        if (r.osPeakExtraMb >= 0.0)
            std::snprintf (peak, sizeof peak, "%.0f (%.0f)", r.peakExtraMb, r.osPeakExtraMb);
        else
            std::snprintf (peak, sizeof peak, "%.0f", r.peakExtraMb);
        const auto& t = r.times;
        std::snprintf (line, sizeof line, "| %s | %.2f | %.2f | %.2f | %.2f | %.2f | %.2f | **%.2f** | %s | %.0f |\n", label, t.transients, t.stft,
                       t.regions, t.share, t.nmf, t.fold, t.total, peak, r.assetMb);
        report += line;
        std::fputs (line, stdout);
        std::fflush (stdout);
    };

    gss::AssetBuildOptions options;
    std::vector<Run> four;
    for (int i = 0; i < 3; ++i)
    {
        options.threads = 4;
        four.push_back (build (channels, total, sr, options));
    }
    std::sort (four.begin(), four.end(), [] (const Run& a, const Run& b) { return a.times.total < b.times.total; });
    Run median = four[1];
    median.osPeakExtraMb = four[0].osPeakExtraMb >= 0.0 ? four[0].osPeakExtraMb : four[1].osPeakExtraMb;
    for (const Run& r : four)
        median.peakExtraMb = std::max (median.peakExtraMb, r.peakExtraMb);
    row ("4", median);
    for (int threads : { 2, 1 })
    {
        options.threads = threads;
        const std::string label = std::to_string (threads);
        row (label.c_str(), build (channels, total, sr, options));
    }
    gss::AssetBuildOptions quick;
    quick.threads = 4;
    quick.splitTransients = false;
    quick.realNmf = false;
    row ("4, no transients, stand-in layers (as before K7)", build (channels, total, sr, quick));

    report += "\nK7 pass line: 3 minutes on 4 threads <= 20 s, extra peak memory <= 400 MB.\n";
    if (argc > 2 && ! juce::File (juce::String::fromUTF8 (argv[2])).replaceWithText (report))
        std::printf ("could not write %s\n", argv[2]);
    return 0;
}
