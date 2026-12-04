// K6b: the heaviest combinations for the time-domain part of one note, to set the quality
// tiers. A/B (each grain from A or B) and random in-key steps per grain both mean several
// sets of layer streams per note: one per source (A, B) and step offset, each set's grains a
// thinned share of the cloud (Poisson thinning: density p means overlap x p, and the grain
// gain stays the whole cloud's). So a combination costs one TimeVoice per set; this measures:
// - the note-on fill: one thread with the caches cold, and on 4 helper threads (wall clock);
// - the steady time-domain cost in ms per second of output (one thread);
// - the ring memory of one voice.
//
// Usage: gss_bench_combos <sample.wav> [results.md]

#include "core/asset/SlotAsset.h"
#include "core/engine/RealtimeWorkers.h"
#include "core/engine/TimeVoice.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;

double msSince (Clock::time_point t)
{
    return std::chrono::duration<double, std::milli> (Clock::now() - t).count();
}

struct Evictor
{
    std::vector<std::uint64_t> junk = std::vector<std::uint64_t> (64u << 20);
    std::uint64_t sink = 0;
    void operator()()
    {
        std::uint64_t s = 0;
        for (std::size_t i = 0; i < junk.size(); i += 8)
            s += junk[i]++;
        sink += s;
    }
};

struct Combo
{
    const char* name;
    int sets;          // A/B x step variants
    bool sixteen;      // 16 layers instead of 6
    double speed;
};

struct FillJob
{
    gss::TimeVoice* voice;
    int layer;
};

struct Shared
{
    std::vector<FillJob> jobs;
    std::atomic<int> remaining { 0 };
    static void run (void* context, int index) noexcept
    {
        auto* self = static_cast<Shared*> (context);
        const FillJob& j = self->jobs[static_cast<std::size_t> (index)];
        j.voice->fill (j.layer, 512);
        self->remaining.fetch_sub (1, std::memory_order_release);
    }
};

struct Result
{
    double fillMs = 0.0, fillWallMs = 0.0, steadyMsPerSecond = 0.0, ringsMb = 0.0;
};

Result measure (const gss::SlotAsset& asset, const gss::TimeBandLayoutTable& layouts, const Combo& c, float shape,
                gss::RealtimeWorkers& workers, Evictor& evict)
{
    const int ring = 1 << 16;
    std::vector<std::unique_ptr<gss::TimeVoice>> sets;
    for (int s = 0; s < c.sets; ++s)
    {
        sets.push_back (std::make_unique<gss::TimeVoice>());
        sets.back()->prepare (asset, ring, &layouts);
    }
    const double density = 1.0 / c.sets;
    gss::GrainSettings g;
    g.shape = shape;
    g.speed = c.speed;
    g.overlap = 2.0f * static_cast<float> (density);  // this set's share of the cloud
    std::vector<gss::GrainProgram> programs (static_cast<std::size_t> (asset.numLayers));
    for (auto& p : programs)
        p.gain = static_cast<float> (std::sqrt (density));  // grains keep the whole cloud's gain
    auto startAll = [&] (double startSec) {
        g.startSec = startSec;
        for (int s = 0; s < c.sets; ++s)
        {
            gss::LayerStreamSettings stream;
            stream.steps = 2 + (s % 5) - 2;  // step variants around +2
            sets[static_cast<std::size_t> (s)]->start (g, stream, 10u + static_cast<unsigned> (s), programs.data());
        }
    };
    Result r;
    std::vector<double> fills, walls;
    Shared shared;
    for (int rep = 0; rep < 5; ++rep)
    {
        evict();
        auto t = Clock::now();
        startAll (10.0 + 17.0 * rep);
        for (auto& v : sets)
            for (int k = 0; k < asset.numLayers; ++k)
                v->fill (k, 512);
        fills.push_back (msSince (t));

        evict();
        t = Clock::now();
        startAll (12.0 + 17.0 * rep);
        shared.jobs.clear();
        for (auto& v : sets)
            for (int k = 0; k < asset.numLayers; ++k)
                shared.jobs.push_back ({ v.get(), k });
        const int count = static_cast<int> (shared.jobs.size());  // at most 60, well within the queue
        shared.remaining.store (count);
        if (! workers.push (&Shared::run, &shared, count))
            std::printf ("queue full\n");
        while (shared.remaining.load (std::memory_order_acquire) > 0)
            std::this_thread::yield();
        walls.push_back (msSince (t));
    }
    std::sort (fills.begin(), fills.end());
    std::sort (walls.begin(), walls.end());
    r.fillMs = fills[fills.size() / 2];
    r.fillWallMs = walls[walls.size() / 2];
    // Steady: 4 s of output, all sets.
    const int sr = asset.sampleRate, block = 256;
    std::vector<float> l (block), rr (block);
    const auto t = Clock::now();
    for (int done = 0; done < 4 * sr; done += block)
        for (auto& v : sets)
            v->render (l.data(), rr.data(), block);
    r.steadyMsPerSecond = msSince (t) / 4.0;
    // Rings: what one TimeVoice's streams allocate (full ring + the band pool), times the sets.
    const gss::TimeBandLayout& narrowest = layouts.at (layouts.size() - 1);
    double floats = 2.0 * ring;
    for (const auto& band : narrowest.bands)
        floats += 2.0 * ring * band.fftSize / asset.fftSize;
    r.ringsMb = c.sets * asset.numLayers * floats * 4.0 / 1048576.0;
    return r;
}
} // namespace

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf ("usage: gss_bench_combos <sample.wav> [results.md]\n");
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
    const gss::SlotAsset six = gss::buildSlotAsset (channels, 2, total, sr, gss::Key { 9, gss::Mode::major });
    gss::AssetBuildOptions sixteenLayers;
    sixteenLayers.numLayers = 16;
    const gss::SlotAsset sixteen = gss::buildSlotAsset (channels, 2, total, sr, gss::Key { 9, gss::Mode::major }, sixteenLayers);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, six.fftSize, gss::timeBandSemitones (0.6f));
    gss::RealtimeWorkers workers;
    workers.start (4);
    Evictor evict;

    std::string report = "# K6b heavy combinations, time-domain part of one note (generated)\n\n";
    report += "- " + (juce::SystemStats::getCpuModel() + ", " + juce::SystemStats::getOperatingSystemName() + ", "
                      + juce::Time::getCurrentTime().toString (true, true)).toStdString() + "\n";
    report += "- A/B and random steps per grain = one set of layer streams per source and step offset, each with its share of\n"
              "  the grains (Poisson thinning). Fill: up to the first 512 samples, caches flushed, median of 5; wall clock on 4\n"
              "  helper threads (woken by semaphore). Steady: ms of one thread per second of output. Rings: 65536 samples per\n"
              "  stream plus the band pool for the narrowest layout.\n\n";
    report += "| combination | sets | layers | shape | fill ms (1 thread) | fill wall ms (4 helpers) | steady ms/s | rings / voice MB |\n"
              "|---|---:|---:|---:|---:|---:|---:|---:|\n";
    std::printf ("%s", report.c_str());
    const Combo combos[] { { "base", 1, false, 1.0 }, { "A/B", 2, false, 1.0 }, { "random steps +-1", 3, false, 1.0 },
                           { "random steps +-2", 5, false, 1.0 }, { "A/B x random +-2", 10, false, 1.0 }, { "16 layers", 1, true, 1.0 },
                           { "16 layers x A/B", 2, true, 1.0 }, { "scan 4x", 1, false, 4.0 } };
    for (const Combo& c : combos)
        for (float shape : { 0.0f, 0.4f, 0.5f })
        {
            const gss::SlotAsset& asset = c.sixteen ? sixteen : six;
            const Result r = measure (asset, layouts, c, shape, workers, evict);
            char line[256];
            std::snprintf (line, sizeof line, "| %s | %d | %d | %.1f | %.1f | %.1f | %.1f | %.0f |\n", c.name, c.sets, asset.numLayers, shape,
                           r.fillMs, r.fillWallMs, r.steadyMsPerSecond, r.ringsMb);
            report += line;
            std::fputs (line, stdout);
            std::fflush (stdout);
        }
    report += "\nBudget: fill wall <= 5.3 ms (the reported latency); steady: 30 % of a core = 300 ms/s on the reference machine\n"
              "(about 1.7x slower), less what the spectral tiles and the other voice use.\n";
    if (argc > 2 && ! juce::File (juce::String::fromUTF8 (argv[2])).replaceWithText (report))
        std::printf ("could not write %s\n", argv[2]);
    return 0;
}
