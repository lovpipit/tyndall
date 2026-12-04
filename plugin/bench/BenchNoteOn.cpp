// K5: note-on cost of the time-domain engine for an 8-note chord (6 layers per voice): filling
// every layer stream up to where the first block's grains read, directly (one thread, or shared
// with helper threads) and from a start-window cache, with the cache's memory and build time.
//
// Usage: gss_bench_noteon <sample.wav> [results.md] [single | denormals]
//   single: one note on 1..6 threads only; denormals: one note on one thread, the default asset
//   (real NMF) and one with the stand-in layers, with denormals flushed to zero or not.
// The sample is looped to 3 minutes so the asset has its full size.

#include "core/asset/SlotAsset.h"
#include "core/engine/TimeVoice.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#if defined(_M_X64) || defined(__x86_64__)
  #include <immintrin.h>
#endif

#if defined(_M_X64) || defined(__x86_64__)
  #include <immintrin.h>
  #define GSS_PAUSE() _mm_pause()
#else
  #define GSS_PAUSE() std::this_thread::yield()
#endif

namespace
{
using Clock = std::chrono::steady_clock;

double microsSince (Clock::time_point t)
{
    return std::chrono::duration<double, std::micro> (Clock::now() - t).count();
}

double median (std::vector<double> v)
{
    std::sort (v.begin(), v.end());
    return v.empty() ? 0.0 : v[v.size() / 2];
}

// Helper threads spinning for work: the best case (already awake, no wake-up latency).
class Helpers
{
public:
    explicit Helpers (int count)
    {
        for (int i = 0; i < count; ++i)
            threads.emplace_back ([this] { loop(); });
    }
    ~Helpers()
    {
        quit.store (true);
        for (auto& t : threads)
            t.join();
    }
    // Runs job (i) for i in [0, jobs) on the helpers and the calling thread.
    void run (int jobs, const std::function<void (int)>& job)
    {
        work = &job;
        jobCount = jobs;
        next.store (0);
        idle.store (0);
        generation.fetch_add (1, std::memory_order_release);
        for (int i; (i = next.fetch_add (1)) < jobs;)
            job (i);
        while (idle.load (std::memory_order_acquire) < static_cast<int> (threads.size()))
            GSS_PAUSE();
    }

private:
    void loop()
    {
        std::uint64_t seen = 0;
        for (;;)
        {
            std::uint64_t g;
            while ((g = generation.load (std::memory_order_acquire)) == seen)
            {
                if (quit.load())
                    return;
                GSS_PAUSE();
            }
            seen = g;
            for (int i; (i = next.fetch_add (1)) < jobCount;)
                (*work) (i);
            idle.fetch_add (1, std::memory_order_release);
        }
    }

    std::vector<std::thread> threads;
    std::atomic<std::uint64_t> generation { 0 };
    std::atomic<int> next { 0 }, idle { 0 };
    std::atomic<bool> quit { false };
    int jobCount = 0;
    const std::function<void (int)>* work = nullptr;
};

// Reads through a buffer larger than the caches, so each note-on finds asset and windows cold.
struct Evictor
{
    std::vector<std::uint64_t> junk = std::vector<std::uint64_t> (64u << 20);  // 512 MB
    std::uint64_t sink = 0;
    void operator()()
    {
        std::uint64_t s = 0;
        for (std::size_t i = 0; i < junk.size(); i += 8)
            s += junk[i]++;
        sink += s;
    }
};

struct Case
{
    float shape;
    double spray;
};

struct Result
{
    int bands = 1;
    double framesPerLayer = 0.0;
    double ringMegabytes = 0.0;
    double voiceUs = 0.0;          // one voice, direct, one thread
    double chordMs[4] {};          // chord, direct, on 1 / 2 / 4 / 8 threads
    double hitUs = 0.0;            // chord from the cache, one thread
    double hitTopUpFrames = 0.0;   // frames still rendered per layer after a hit
    double windowKb = 0.0;         // one window (layer x degree)
    double cacheMb = 0.0;          // 29 degrees + the unpitched share, 6 layers
    double buildMs = 0.0;          // building that cache, one thread
};

constexpr int chordSteps[8] { 0, -7, -3, 2, 4, 7, 9, 14 };  // voice 0 owns the unpitched share
constexpr int block = 256;                                   // the reported latency: 256 samples
constexpr int minDegree = -14, maxDegree = 14;

gss::LayerStreamSettings voiceStream (int steps, bool owner)
{
    gss::LayerStreamSettings s;
    s.steps = steps;
    s.withStatic = owner;
    return s;
}

Result measure (const gss::SlotAsset& asset, const gss::TimeBandLayoutTable& layouts, const Case& c, int repeats, Evictor& evict)
{
    Result result;
    const int layers = asset.numLayers;
    gss::GrainSettings g;
    g.shape = c.shape;
    g.spraySec = c.spray;
    // Ring size: the note-on window plus a frame (power of two).
    int ring = 1 << 16;
    {
        gss::TimeVoice probe;
        probe.prepare (asset, 1 << 19, &layouts);
        g.startSec = 60.0;
        probe.start (g, voiceStream (0, true), 1);
        int most = 0;
        for (int k = 0; k < layers; ++k)
            most = std::max (most, probe.framesToFill (k, block));
        while (ring < (most + 2) * asset.hop + asset.fftSize)
            ring *= 2;
        result.bands = probe.numBands();
        double floats = 0.0;
        for (int b = 0; b < probe.numBands(); ++b)
            floats += 2.0 * ring * (probe.layout() != nullptr ? probe.layout()->bands[static_cast<std::size_t> (b)].fftSize : asset.fftSize) / asset.fftSize;
        result.ringMegabytes = layers * floats * 4.0 / 1048576.0;
    }
    std::vector<gss::TimeVoice> voices (8);
    for (auto& v : voices)
        v.prepare (asset, ring, &layouts);
    gss::TimeVoice builder;
    builder.prepare (asset, ring, &layouts);
    const int numDegrees = maxDegree - minDegree + 1;
    std::vector<gss::StartWindow> windows (static_cast<std::size_t> ((numDegrees + 1) * layers));  // [degree][layer], then the unpitched share
    auto window = [&] (int degreeIndex, int layer) -> gss::StartWindow& { return windows[static_cast<std::size_t> (degreeIndex * layers + layer)]; };

    std::vector<double> voiceUs, chord[4], hitUs, buildMs, frames, topUp;
    for (int r = 0; r < repeats; ++r)
    {
        g.startSec = 10.0 + 13.0 * r;  // a new place in the sample for every note-on
        auto startChord = [&] {
            for (int v = 0; v < 8; ++v)
                voices[static_cast<std::size_t> (v)].start (g, voiceStream (chordSteps[v], v == 0), 100u + static_cast<unsigned> (v));
        };
        // One voice, direct.
        evict();
        auto t = Clock::now();
        voices[0].start (g, voiceStream (2, true), 1);
        int filled = 0;
        for (int k = 0; k < layers; ++k)
        {
            filled += voices[0].framesToFill (k, block);
            voices[0].fill (k, block);
        }
        voiceUs.push_back (microsSince (t));
        frames.push_back (filled / static_cast<double> (layers));
        // The chord, direct, one thread.
        evict();
        t = Clock::now();
        startChord();
        for (auto& v : voices)
            for (int k = 0; k < layers; ++k)
                v.fill (k, block);
        chord[0].push_back (microsSince (t) / 1000.0);
        // The cache for this start position: every degree's window, and the unpitched share.
        t = Clock::now();
        for (int d = 0; d <= numDegrees; ++d)
        {
            const bool unpitched = d == numDegrees;
            gss::LayerStreamSettings s = voiceStream (unpitched ? 0 : minDegree + d, false);
            s.withPitched = ! unpitched;
            s.withStatic = unpitched;
            builder.start (g, s, 1);
            for (int k = 0; k < layers; ++k)
            {
                builder.fill (k, block);
                builder.stream (k).capture (window (d, k));
            }
        }
        buildMs.push_back (microsSince (t) / 1000.0);
        // The chord from the cache.
        evict();
        t = Clock::now();
        int toppedUp = 0;
        for (int v = 0; v < 8; ++v)
        {
            gss::TimeVoice& voice = voices[static_cast<std::size_t> (v)];
            voice.start (g, voiceStream (chordSteps[v], v == 0), 100u + static_cast<unsigned> (v));
            for (int k = 0; k < layers; ++k)
            {
                if (! voice.startFrom (k, window (chordSteps[v] - minDegree, k), v == 0 ? &window (numDegrees, k) : nullptr))
                    std::printf ("  cache miss: voice %d layer %d\n", v, k);
                toppedUp += voice.framesToFill (k, block);
                voice.fill (k, block);
            }
        }
        hitUs.push_back (microsSince (t));
        topUp.push_back (toppedUp / (8.0 * layers));
    }
    // The chord, direct, shared with helper threads.
    const int threadCounts[4] { 1, 2, 4, 8 };
    for (int i = 1; i < 4; ++i)
    {
        Helpers helpers (threadCounts[i] - 1);
        const std::function<void (int)> job = [&] (int j) { voices[static_cast<std::size_t> (j / layers)].fill (j % layers, block); };
        for (int r = 0; r < repeats; ++r)
        {
            g.startSec = 10.0 + 13.0 * r;
            evict();
            const auto t = Clock::now();
            for (int v = 0; v < 8; ++v)
                voices[static_cast<std::size_t> (v)].start (g, voiceStream (chordSteps[v], v == 0), 100u + static_cast<unsigned> (v));
            helpers.run (8 * layers, job);
            chord[i].push_back (microsSince (t) / 1000.0);
        }
    }
    std::size_t bytes = 0;
    for (const auto& w : windows)
        bytes += w.bytes();
    result.framesPerLayer = median (frames);
    result.voiceUs = median (voiceUs);
    for (int i = 0; i < 4; ++i)
        result.chordMs[i] = median (chord[i]);
    result.hitUs = median (hitUs);
    result.hitTopUpFrames = median (topUp);
    result.windowKb = static_cast<double> (window (chordSteps[3] - minDegree, 0).bytes()) / 1024.0;
    result.cacheMb = static_cast<double> (bytes) / 1048576.0;
    result.buildMs = median (buildMs);
    return result;
}
// One note (mono): its 6 layer streams filled on 1 / 2 / 3 / 6 threads (one layer per job).
void measureSingle (const gss::SlotAsset& asset, const gss::TimeBandLayoutTable& layouts, const Case& c, int repeats, Evictor& evict,
                    double ms[4], int& bands)
{
    const int layers = asset.numLayers;
    gss::GrainSettings g;
    g.shape = c.shape;
    g.spraySec = c.spray;
    gss::TimeVoice voice;
    voice.prepare (asset, 1 << 17, &layouts);
    const int threadCounts[4] { 1, 2, 3, 6 };
    for (int i = 0; i < 4; ++i)
    {
        std::unique_ptr<Helpers> helpers (threadCounts[i] > 1 ? new Helpers (threadCounts[i] - 1) : nullptr);
        const std::function<void (int)> job = [&] (int k) { voice.fill (k, block); };
        std::vector<double> times;
        for (int r = 0; r < repeats; ++r)
        {
            g.startSec = 10.0 + 13.0 * r;
            evict();
            const auto t = Clock::now();
            voice.start (g, voiceStream (2, true), 7);
            if (helpers != nullptr)
                helpers->run (layers, job);
            else
                for (int k = 0; k < layers; ++k)
                    voice.fill (k, block);
            times.push_back (microsSince (t) / 1000.0);
        }
        ms[i] = median (times);
    }
    bands = voice.numBands();
}
} // namespace

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf ("usage: gss_bench_noteon <sample.wav> [results.md]\n");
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

    // The shared layouts: built once per instance instead of per voice at note-on.
    gss::TimeBandLayoutTable layouts;
    auto t = Clock::now();
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    const double tableMs = microsSince (t) / 1000.0;
    std::vector<double> own;
    for (int i = 0; i < 21; ++i)
    {
        gss::TimeBandLayout layout;
        t = Clock::now();
        layout.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
        own.push_back (microsSince (t));
    }

    if (argc > 3 && std::string (argv[3]) == "denormals")
    {
        gss::AssetBuildOptions standIn;
        standIn.realNmf = false;
        const gss::SlotAsset quick = gss::buildSlotAsset (channels, 2, total, sr, gss::Key { 9, gss::Mode::major }, standIn);
        std::string text = "# Note-on fill and denormals (generated)\n\n| asset | shape | flush to zero | 1 thread ms |\n|---|---:|---|---:|\n";
        std::printf ("%s", text.c_str());
        Evictor evict;
        for (const float shape : { 0.0f, 0.4f, 0.5f })
            for (int a = 0; a < 2; ++a)
                for (int flush = 0; flush < 2; ++flush)
                {
#if defined(_M_X64) || defined(__x86_64__)
                    const unsigned int saved = _mm_getcsr();
                    if (flush != 0)
                        _mm_setcsr (saved | 0x8040);  // FTZ and DAZ
#endif
                    double ms[4];
                    int bands = 1;
                    measureSingle (a == 0 ? asset : quick, layouts, Case { shape, 0.15 }, 9, evict, ms, bands);
#if defined(_M_X64) || defined(__x86_64__)
                    _mm_setcsr (saved);
#endif
                    char row[256];
                    std::snprintf (row, sizeof row, "| %s | %.1f | %s | %.2f |\n", a == 0 ? "real NMF" : "stand-in layers", shape,
                                   flush != 0 ? "yes" : "no", ms[0]);
                    text += row;
                    std::fputs (row, stdout);
                    std::fflush (stdout);
                }
        if (argc > 2)
            juce::File (juce::String::fromUTF8 (argv[2])).replaceWithText (text);
        return 0;
    }
    if (argc > 3 && std::string (argv[3]) == "single")
    {
        std::string mono = "# K5 note-on fill, one note (mono), 6 layers (generated)\n\n";
        mono += "- " + (juce::SystemStats::getCpuModel() + ", " + juce::SystemStats::getOperatingSystemName() + ", "
                        + juce::Time::getCurrentTime().toString (true, true)).toStdString() + "\n";
        mono += "- Steps +2, owns the unpitched share; first block 256 samples; caches flushed before each note-on; medians of 9.\n"
                "- The 6 layer streams are filled one per job on 1 / 2 / 3 / 6 threads (helpers spinning: best case).\n\n"
                "| shape | spray s | bands | 1 thread ms | 2 | 3 | 6 |\n|---:|---:|---:|---:|---:|---:|---:|\n";
        std::printf ("%s", mono.c_str());
        Evictor evict;
        const Case singles[] { { 0.0f, 0.15 }, { 0.2f, 0.15 }, { 0.3f, 0.15 }, { 0.4f, 0.15 }, { 0.5f, 0.15 }, { 0.6f, 0.15 }, { 0.0f, 0.5 }, { 0.4f, 0.5 } };
        for (const Case& c : singles)
        {
            double ms[4];
            int bands = 1;
            measureSingle (asset, layouts, c, 9, evict, ms, bands);
            char row[256];
            std::snprintf (row, sizeof row, "| %.1f | %.2f | %d | %.2f | %.2f | %.2f | %.2f |\n", c.shape, c.spray, bands, ms[0], ms[1], ms[2], ms[3]);
            mono += row;
            std::fputs (row, stdout);
            std::fflush (stdout);
        }
        mono += "\nPass line: <= 5.3 ms wall clock (the reported latency).\n";
        if (! juce::File (juce::String::fromUTF8 (argv[2])).replaceWithText (mono))
            std::printf ("could not write %s\n", argv[2]);
        return 0;
    }

    std::string report = "# K5 note-on fill (8-note chord, 6 layers per voice, generated)\n\n";
    report += "- " + (juce::SystemStats::getCpuModel() + ", " + juce::String (juce::SystemStats::getNumPhysicalCpus())
                      + " cores, " + juce::SystemStats::getOperatingSystemName() + ", "
                      + juce::Time::getCurrentTime().toString (true, true)).toStdString() + "\n";
    char line[512];
    std::snprintf (line, sizeof line,
                   "- Band layouts: a table of all %d (%.1f MB) built in %.1f ms per instance; building one per voice took %.0f us.\n",
                   layouts.size(), static_cast<double> (layouts.bytes()) / 1048576.0, tableMs, median (own));
    report += line;
    report += "- Chord steps 0 (owns the unpitched share), -7, -3, +2, +4, +7, +9, +14; first block 256 samples; each note-on at a new\n"
              "  place in the sample with the caches flushed (512 MB read through) before it. Medians of 9 note-ons.\n"
              "- Direct: start + render every layer stream up to the first block. Helper threads spin (no wake-up latency: best case).\n"
              "- Cache: windows for degrees -14..+14 plus the unpitched share, per layer, at the note's start position; a hit copies\n"
              "  them into the voice's rings.\n\n";
    report += "| shape | spray s | bands | frames / layer | rings / voice MB | 1 voice us | chord ms 1 thread | 2 | 4 | 8 | chord from cache us | top-up frames | window kB | cache MB / slot | cache build ms |\n"
              "|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|\n";
    std::printf ("%s", report.c_str());
    Evictor evict;
    const Case cases[] { { 0.0f, 0.15 }, { 0.2f, 0.15 }, { 0.4f, 0.15 }, { 0.6f, 0.15 }, { 0.0f, 0.5 }, { 0.4f, 0.5 } };
    for (const Case& c : cases)
    {
        const Result r = measure (asset, layouts, c, 9, evict);
        std::snprintf (line, sizeof line, "| %.1f | %.2f | %d | %.1f | %.1f | %.0f | %.2f | %.2f | %.2f | %.2f | %.0f | %.2f | %.0f | %.0f | %.0f |\n",
                       c.shape, c.spray, r.bands, r.framesPerLayer, r.ringMegabytes, r.voiceUs, r.chordMs[0], r.chordMs[1], r.chordMs[2],
                       r.chordMs[3], r.hitUs, r.hitTopUpFrames, r.windowKb, r.cacheMb, r.buildMs);
        report += line;
        std::fputs (line, stdout);
        std::fflush (stdout);
    }
    report += "\nK5 pass line: the chord's fill <= 5.3 ms wall clock (the reported latency), else the start-window cache is required.\n";
    if (argc > 2 && ! juce::File (juce::String::fromUTF8 (argv[2])).replaceWithText (report))
        std::printf ("could not write %s\n", argv[2]);
    return 0;
}
