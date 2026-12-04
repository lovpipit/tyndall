// K6 (mono): the instrument played in real time. A melody (a note every 250 ms, some
// legato) is rendered block by block at the pace a host would ask for it, and the audio
// thread's time per block is measured: its mean share of one core and the 99.9th percentile
// against the block's length (pass: <= 50 %). Note-on fills go to helper threads (or, for
// comparison, run inline); notes whose time-domain part had to start late are counted.
//
// Usage: gss_bench_instrument <sample.wav> <results.md> [quick | ab | assets | layers | live | stage3]
//   quick: the main table cut to what a paid machine's minutes allow (the macOS one): three
//   configurations, five shapes, one run each (about a minute and a half).
//   ab: with / without rendering a frame ahead; assets: the asset with its transients apart
//   (the default build) against one of the whole input, run alternately; layers (stage 3,
//   S3-1): every layer on its own playhead (offsets, speeds, sprays: six groups of attacks, each
//   filtered) against all on the main one, run alternately; live (stage 3, second batch): the
//   controls left alone, swept every block (speed, spray, density, grain length, snap, the
//   layers' volumes: carried onto the sounding note), and swept with Position scrubbed too (the
//   note started again as often as allowed, every 40 ms), run alternately.

#include "core/asset/SlotAsset.h"
#include "core/engine/Instrument.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
  #define NOMINMAX
  #include <windows.h>
#elif defined(__APPLE__)
  #include <mach/mach.h>
  #include <mach/mach_time.h>
  #include <mach/thread_policy.h>
  #include <pthread.h>
  #include <pthread/qos.h>
#endif

namespace
{
using Clock = std::chrono::steady_clock;

void raisePriority()
{
#ifdef _WIN32
    SetThreadPriority (GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
#elif defined(__APPLE__)
    // (As the plug-in's helpers ask, ThreadPriority.cpp. GSS_BENCH_DEFAULT_QOS=1 leaves the threads
    // as the system starts them, to measure what the asking is worth.)
    if (std::getenv ("GSS_BENCH_DEFAULT_QOS") == nullptr)
        pthread_set_qos_class_self_np (QOS_CLASS_USER_INTERACTIVE, 0);
#endif
}

// The thread that stands for the host's audio thread. On macOS a host's is a real-time thread
// (the time-constraint policy: so much computation every period, to a deadline), which the
// system keeps on a fast core at speed; a thread that merely sleeps between blocks is taken
// for idle work and wakes slow (the first macOS run: block 256, where this loop sleeps, read
// 17 % where block 64, where it spins, read 2 %). GSS_BENCH_NO_REALTIME=1: as before, to compare.
void raiseAudioThread()
{
#if defined(__APPLE__)
    if (std::getenv ("GSS_BENCH_NO_REALTIME") == nullptr && std::getenv ("GSS_BENCH_DEFAULT_QOS") == nullptr)
    {
        mach_timebase_info_data_t base {};
        mach_timebase_info (&base);
        const double perMs = 1.0e6 * static_cast<double> (base.denom) / static_cast<double> (base.numer);
        thread_time_constraint_policy_data_t policy {};
        policy.period = static_cast<std::uint32_t> (2.9 * perMs);       // (a block of 128 at 44.1 kHz)
        policy.computation = static_cast<std::uint32_t> (1.45 * perMs);
        policy.constraint = static_cast<std::uint32_t> (2.9 * perMs);
        policy.preemptible = 1;
        const kern_return_t done = thread_policy_set (pthread_mach_thread_np (pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                                                      reinterpret_cast<thread_policy_t> (&policy), THREAD_TIME_CONSTRAINT_POLICY_COUNT);
        std::printf ("(the audio thread: real-time, %s)\n", done == KERN_SUCCESS ? "granted" : "REFUSED");
        return;
    }
#endif
    raisePriority();
}

// The helpers. GSS_BENCH_HELPERS_REALTIME=1 (macOS): real-time threads too, as the plug-in makes
// them when a host gives its audio workgroup (ARCHITECTURE 13.35; there is no workgroup here, so
// this measures what being real-time alone is worth): no period, 2.9 ms to compute, due in 2.9 ms.
void raiseHelper()
{
#if defined(__APPLE__)
    if (std::getenv ("GSS_BENCH_HELPERS_REALTIME") != nullptr)
    {
        mach_timebase_info_data_t base {};
        mach_timebase_info (&base);
        const double perMs = 1.0e6 * static_cast<double> (base.denom) / static_cast<double> (base.numer);
        thread_time_constraint_policy_data_t policy {};
        policy.period = 0;
        policy.computation = static_cast<std::uint32_t> (2.9 * perMs);
        policy.constraint = static_cast<std::uint32_t> (2.9 * perMs);
        policy.preemptible = 1;
        const kern_return_t done = thread_policy_set (pthread_mach_thread_np (pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                                                      reinterpret_cast<thread_policy_t> (&policy), THREAD_TIME_CONSTRAINT_POLICY_COUNT);
        std::printf ("(a helper: real-time, %s)\n", done == KERN_SUCCESS ? "granted" : "REFUSED");
        return;
    }
#endif
    raisePriority();
}

struct Note
{
    double at, length;
    int steps;
};

std::vector<Note> melody (double seconds)
{
    std::vector<Note> notes;
    std::mt19937 rng (11);
    std::uniform_int_distribution<int> step (-7, 7);
    for (double t = 0.1; t < seconds - 0.6; t += 0.25)
    {
        const bool legato = (rng() % 4) == 0;  // a quarter of the notes overlap the next
        notes.push_back ({ t, legato ? 0.3 : 0.2, step (rng) });
    }
    return notes;
}

struct Result
{
    double meanPercent = 0.0, p999Percent = 0.0, maxPercent = 0.0;
    int notes = 0, late = 0;
    double worstLateMs = 0.0;
    int displaced = 0;
    int restarts = 0;
    double fillWallMs = 0.0, worstFillWallMs = 0.0, fillWorkMs = 0.0;  // per note-on fill on the helpers (means)
    double longestWaitMs = 0.0;  // for frames ahead
    int slowWaits = 0, aheadHere = 0;
};

Result run (const gss::SlotAsset& asset, const gss::TimeBandLayoutTable& layouts, gss::RealtimeWorkers* workers, float shape, int block,
            double seconds, bool ahead = true, bool layered = false, int live = 0)
{
    gss::Instrument instrument;
    instrument.prepare (asset, layouts, workers, 256);
    instrument.setRenderAhead (ahead);
    gss::InstrumentSettings settings;
    settings.grains.shape = shape;
    settings.grains.startSec = 20.0;
    if (layered)
    {
        const double speeds[] { 0.5, 1.0, 1.5, 2.0, 0.75, 1.25 }, sprays[] { 1.0, 2.0, 0.5, 1.0, 2.0, 0.5 };
        for (int k = 0; k < asset.numLayers; ++k)
        {
            settings.layers[static_cast<std::size_t> (k)].offsetSec = 0.3 * k;
            settings.layers[static_cast<std::size_t> (k)].speedScale = speeds[k % 6];
            settings.layers[static_cast<std::size_t> (k)].sprayScale = sprays[k % 6];
        }
    }
    instrument.setSettings (settings);
    const auto notes = melody (seconds);
    const int sr = asset.sampleRate;
    const auto total = static_cast<std::int64_t> (seconds * sr);
    std::vector<float> l (static_cast<std::size_t> (block)), r (l.size());
    std::vector<double> times;
    times.reserve (static_cast<std::size_t> (total / block + 1));
    const double period = static_cast<double> (block) / sr;
    const auto begin = Clock::now();
    std::size_t next = 0;
    std::vector<std::pair<std::int64_t, int>> offs;  // pending note-offs: sample, key
    offs.reserve (notes.size());
    int key = 0;
    for (std::int64_t at = 0; at < total; at += block)
    {
        // The host asks for the block when its period starts.
        const auto due = begin + std::chrono::duration_cast<Clock::duration> (std::chrono::duration<double> (static_cast<double> (at) / sr));
        while (Clock::now() < due)
        {
            if (due - Clock::now() > std::chrono::microseconds (1500))
                std::this_thread::sleep_for (std::chrono::milliseconds (1));
        }
        const auto t0 = Clock::now();
        if (live > 0)
        {
            const double t = static_cast<double> (at) / sr, w = 2.0 * 3.14159265358979 * t;
            settings.grains.speed = 1.0 + 0.5 * std::sin (w / 2.0);
            settings.grains.spraySec = 0.15 + 0.1 * std::sin (w / 3.0);
            settings.grains.overlap = static_cast<float> (2.0 + std::sin (w / 5.0));
            settings.grains.lengthScale = static_cast<float> (1.0 + 0.5 * std::sin (w / 7.0));
            settings.snapStrength = static_cast<float> (0.75 + 0.25 * std::sin (w / 4.0));
            for (int k = 0; k < asset.numLayers; ++k)
                settings.layers[static_cast<std::size_t> (k)].gain = static_cast<float> (0.75 + 0.25 * std::sin (w / (2.0 + k)));
            if (live > 1)
                settings.grains.startSec = 20.0 + 2.0 * std::sin (w / 3.0);
            instrument.setSettings (settings);
        }
        for (; next < notes.size() && static_cast<std::int64_t> (notes[next].at * sr) < at + block; ++next)
        {
            const auto on = static_cast<std::int64_t> (notes[next].at * sr);
            instrument.noteOn (++key, notes[next].steps, 1.0f, static_cast<int> (std::max<std::int64_t> (0, on - at)));
            offs.push_back ({ static_cast<std::int64_t> ((notes[next].at + notes[next].length) * sr), key });
        }
        for (auto it = offs.begin(); it != offs.end();)
            if (it->first < at + block)
            {
                instrument.noteOff (it->second, static_cast<int> (std::max<std::int64_t> (0, it->first - at)));
                it = offs.erase (it);
            }
            else
                ++it;
        instrument.render (l.data(), r.data(), static_cast<int> (std::min<std::int64_t> (block, total - at)));
        times.push_back (std::chrono::duration<double> (Clock::now() - t0).count());
    }
    Result result;
    double sum = 0.0;
    for (double t : times)
        sum += t;
    std::vector<double> sorted = times;
    std::sort (sorted.begin(), sorted.end());
    result.meanPercent = 100.0 * sum / (static_cast<double> (times.size()) * period);
    result.p999Percent = 100.0 * sorted[std::min (sorted.size() - 1, static_cast<std::size_t> (0.999 * static_cast<double> (sorted.size())))] / period;
    result.maxPercent = 100.0 * sorted.back() / period;
    result.notes = instrument.stats().notes;
    result.late = instrument.stats().lateNotes;
    result.worstLateMs = instrument.stats().worstLateMs;
    result.displaced = instrument.stats().displacedGrains;
    result.restarts = instrument.stats().restarts;
    return result;
}
// Stage 3's heavier settings (S3-4 .. S3-6): Classic (flat, or with curves apart), A/B at half
// (B the same sample), grains a random step up or down (one or two): the instrument prepared for
// each, the melody as run(); also its memory.
struct Stage3
{
    const char* name;
    bool classic = false, curves = false, ab = false;
    int steps = 0;
    bool placed = false;  // stage 5a: the layers' clouds apart, spreading, some far
    gss::PrismChord prism = gss::PrismChord::off;  // stage 5d: every layer's prism (amount 0.5), its dispersion, an orbit heard with Doppler
    bool disperse = false, doppler = false;
    gss::GrainGlitch glitch {};  // (2026-11-09) every layer's glitches
    bool glitchAttacks = false;
    gss::GravityWell well {};    // (2026-11-09) the well (its modes)
};

Result runStage3 (const gss::SlotAsset& asset, const gss::TimeBandLayoutTable& layouts, gss::RealtimeWorkers* workers, float shape, int block,
                  double seconds, const Stage3& config, std::size_t& bytes, bool aheadOnHelpers = true, double helpShare = -1.0)
{
    gss::Instrument instrument;
    instrument.prepare (asset, config.ab ? &asset : nullptr, layouts, workers, 256, 0, config.classic, config.steps,
                        gss::particle::everyLayer (gss::particle::prismVoices (config.prism)));
    instrument.setFramesAheadOnHelpers (aheadOnHelpers);
    if (helpShare >= 0.0)
        instrument.setHelpShare (helpShare);
    bytes = instrument.bytes();
    gss::InstrumentSettings settings;
    settings.grains.shape = shape;
    settings.grains.startSec = 20.0;
    settings.layerMode = config.classic ? gss::LayerMode::classic : gss::LayerMode::modern;
    if (config.curves)
    {
        settings.curves.offset.tilt = 0.5f;
        settings.curves.speed.tilt = 0.3f;
        settings.curves.volume.tilt = 0.5f;
    }
    if (config.ab)
        settings.mixB = 0.5f;
    settings.randomSteps = config.steps;
    if (config.placed)
    {
        for (std::size_t k = 0; k < settings.places.size(); ++k)
            settings.places[k] = { -0.8f + 0.32f * static_cast<float> (k % 6), 0.25f * static_cast<float> (k % 4), 0.5f };
        settings.wholePlace = { 0.0f, 0.5f, 0.6f };
    }
    for (std::size_t k = 0; k < settings.particles.size(); ++k)
    {
        gss::LayerParticle& q = settings.particles[k];
        q.prism = config.prism;
        q.prismAmount = 0.5f;
        q.prismWidth = 0.7f;
        if (config.disperse)
        {
            q.disperseSec = 0.2f;
            q.order = gss::DisperseOrder::random;
        }
        if (config.doppler)
        {
            settings.motions[k].kind = gss::Motion::orbit;
            settings.motions[k].amount = 0.8f;
            settings.motions[k].doppler = true;
        }
    }
    settings.glitches.fill (config.glitch);
    settings.well = config.well;
    settings.glitchAttacks = config.glitchAttacks;
    instrument.setSettings (settings);
    const auto notes = melody (seconds);
    const int sr = asset.sampleRate;
    const auto total = static_cast<std::int64_t> (seconds * sr);
    std::vector<float> l (static_cast<std::size_t> (block)), r (l.size());
    std::vector<double> times;
    times.reserve (static_cast<std::size_t> (total / block + 1));
    const double period = static_cast<double> (block) / sr;
    const auto begin = Clock::now();
    std::size_t next = 0;
    std::vector<std::pair<std::int64_t, int>> offs;
    offs.reserve (notes.size());
    int key = 0;
    for (std::int64_t at = 0; at < total; at += block)
    {
        const auto due = begin + std::chrono::duration_cast<Clock::duration> (std::chrono::duration<double> (static_cast<double> (at) / sr));
        while (Clock::now() < due)
            if (due - Clock::now() > std::chrono::microseconds (1500))
                std::this_thread::sleep_for (std::chrono::milliseconds (1));
        const auto t0 = Clock::now();
        for (; next < notes.size() && static_cast<std::int64_t> (notes[next].at * sr) < at + block; ++next)
        {
            const auto on = static_cast<std::int64_t> (notes[next].at * sr);
            instrument.noteOn (++key, notes[next].steps, 1.0f, static_cast<int> (std::max<std::int64_t> (0, on - at)));
            offs.push_back ({ static_cast<std::int64_t> ((notes[next].at + notes[next].length) * sr), key });
        }
        for (auto it = offs.begin(); it != offs.end();)
            if (it->first < at + block)
            {
                instrument.noteOff (it->second, static_cast<int> (std::max<std::int64_t> (0, it->first - at)));
                it = offs.erase (it);
            }
            else
                ++it;
        instrument.render (l.data(), r.data(), static_cast<int> (std::min<std::int64_t> (block, total - at)));
        times.push_back (std::chrono::duration<double> (Clock::now() - t0).count());
    }
    Result result;
    double sum = 0.0;
    for (double x : times)
        sum += x;
    std::vector<double> sorted = times;
    std::sort (sorted.begin(), sorted.end());
    result.meanPercent = 100.0 * sum / (static_cast<double> (times.size()) * period);
    result.p999Percent = 100.0 * sorted[std::min (sorted.size() - 1, static_cast<std::size_t> (0.999 * static_cast<double> (sorted.size())))] / period;
    result.maxPercent = 100.0 * sorted.back() / period;
    result.notes = instrument.stats().notes;
    result.late = instrument.stats().lateNotes;
    result.worstLateMs = instrument.stats().worstLateMs;
    const auto stats = instrument.stats();
    if (stats.fills > 0)
    {
        result.fillWallMs = stats.fillWallMs / stats.fills;
        result.worstFillWallMs = stats.worstFillWallMs;
        result.fillWorkMs = stats.fillWorkMs / stats.fills;
    }
    result.longestWaitMs = stats.longestWaitMs;
    result.slowWaits = stats.slowWaits;
    result.aheadHere = stats.aheadHere;
    return result;
}

// The median of each figure over runs (run-to-run spread on a busy machine is large).
Result medianOf (std::vector<Result> runs)
{
    auto mid = [&] (auto field) {
        std::vector<double> v;
        for (const Result& r : runs)
            v.push_back (static_cast<double> (field (r)));
        std::sort (v.begin(), v.end());
        return v[v.size() / 2];
    };
    Result m;
    m.meanPercent = mid ([] (const Result& r) { return r.meanPercent; });
    m.p999Percent = mid ([] (const Result& r) { return r.p999Percent; });
    m.maxPercent = mid ([] (const Result& r) { return r.maxPercent; });
    m.notes = runs.front().notes;
    m.late = static_cast<int> (mid ([] (const Result& r) { return r.late; }));
    m.worstLateMs = mid ([] (const Result& r) { return r.worstLateMs; });
    m.displaced = static_cast<int> (mid ([] (const Result& r) { return r.displaced; }));
    m.restarts = static_cast<int> (mid ([] (const Result& r) { return r.restarts; }));
    m.fillWallMs = mid ([] (const Result& r) { return r.fillWallMs; });
    m.worstFillWallMs = mid ([] (const Result& r) { return r.worstFillWallMs; });
    m.fillWorkMs = mid ([] (const Result& r) { return r.fillWorkMs; });
    m.longestWaitMs = mid ([] (const Result& r) { return r.longestWaitMs; });
    m.slowWaits = static_cast<int> (mid ([] (const Result& r) { return r.slowWaits; }));
    m.aheadHere = static_cast<int> (mid ([] (const Result& r) { return r.aheadHere; }));
    return m;
}
} // namespace

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf ("usage: gss_bench_instrument <sample.wav> [results.md]\n");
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
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    raiseAudioThread();

    std::string report = "# K6 mono instrument in real time (6 layers, generated)\n\n";
    report += "- " + (juce::SystemStats::getCpuModel() + ", " + juce::SystemStats::getOperatingSystemName() + ", "
                      + juce::Time::getCurrentTime().toString (true, true)).toStdString() + "\n";
    report += "- A note every 250 ms for 6 s (a quarter of them legato), steps -7..+7, latency 256 samples; blocks requested at\n"
              "  real-time pace; time measured on the audio thread (raised priority). Helpers: raised priority, woken per note.\n"
              "- p99.9 / max: block time against the block's length (pass: p99.9 <= 50 %). Late: notes whose time-domain part\n"
              "  started after the note (it then fades in over 10 ms). Medians of 3 runs, configurations interleaved.\n\n";
    report += "| shape | block | helpers | mean % | p99.9 % | max % | notes | late | worst late ms | grains displaced |\n"
              "|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|\n";
    std::printf ("%s", report.c_str());
    gss::RealtimeWorkers two, four;
    two.start (2, raiseHelper);
    four.start (4, raiseHelper);
    struct Config
    {
        int block;
        gss::RealtimeWorkers* workers;
        int helpers;
        bool ahead;
    };
    const bool ab = argc > 3 && std::string (argv[3]) == "ab";
    const bool quick = argc > 3 && std::string (argv[3]) == "quick";
    std::vector<Config> configs;
    std::vector<float> shapes;
    if (ab)
    {
        // Streams a frame ahead (spread over blocks) or only as far as needed, run alternately.
        configs = { { 64, &two, 2, false }, { 64, &two, 2, true }, { 256, &two, 2, false }, { 256, &two, 2, true } };
        shapes = { 0.2f, 0.4f, 0.5f };
    }
    else if (quick)
    {
        configs = { { 64, &two, 2, true }, { 256, &two, 2, true }, { 256, nullptr, 0, true } };
        shapes = { 0.0f, 0.4f, 0.5f, 0.8f, 1.0f };
    }
    else
    {
        configs = { { 64, &two, 2, true }, { 64, &four, 4, true }, { 256, &two, 2, true }, { 256, &four, 4, true },
                    { 1024, &two, 2, true }, { 256, nullptr, 0, true } };
        shapes = { 0.0f, 0.2f, 0.4f, 0.5f, 0.6f, 0.8f, 1.0f };
    }
    const int repeats = quick ? 1 : 3;
    if (argc > 3 && std::string (argv[3]) == "layers")
    {
        report = "# K6 instrument: every layer on its own playhead vs all on the main one (stage 3, S3-1, generated)\n\n";
        report += "- " + (juce::SystemStats::getCpuModel() + ", " + juce::SystemStats::getOperatingSystemName() + ", "
                          + juce::Time::getCurrentTime().toString (true, true)).toStdString() + "\n";
        report += "- As the main table (a note every 250 ms for 6 s, real-time pace, medians of 3 runs). Apart: layer k offset\n"
                  "  0.3 k s, speeds 0.5 / 1 / 1.5 / 2 / 0.75 / 1.25 x, sprays 1 / 2 / 0.5 / 1 / 2 / 0.5 x: six playheads, so six\n"
                  "  groups of attacks, each through its filter.\n\n";
        report += "| shape | block | helpers | layers | mean % | p99.9 % | max % | notes | late | worst late ms |\n"
                  "|---:|---:|---:|---|---:|---:|---:|---:|---:|---:|\n";
        std::printf ("%s", report.c_str());
        const Config pair[2] = { { 64, &two, 2, true }, { 256, &two, 2, true } };
        const char* names[2] = { "together", "apart" };
        char line[256];
        for (float shape : { 0.0f, 0.3f, 0.4f, 0.5f, 0.6f, 1.0f })
        {
            std::vector<Result> runs[2][2];
            for (int r = 0; r < repeats; ++r)
                for (int a = 0; a < 2; ++a)
                    for (int c = 0; c < 2; ++c)
                        runs[a][c].push_back (run (asset, layouts, pair[c].workers, shape, pair[c].block, 6.0, true, a == 1));
            for (int c = 0; c < 2; ++c)
                for (int a = 0; a < 2; ++a)
                {
                    const Result res = medianOf (runs[a][c]);
                    std::snprintf (line, sizeof line, "| %.1f | %d | %d | %s | %.2f | %.1f | %.1f | %d | %d | %.1f |\n", shape, pair[c].block,
                                   pair[c].helpers, names[a], res.meanPercent, res.p999Percent, res.maxPercent, res.notes, res.late, res.worstLateMs);
                    report += line;
                    std::fputs (line, stdout);
                    std::fflush (stdout);
                }
        }
        report += "\nK6 pass line: mean <= 30 % of a core on the reference machine (about 1.7x this one); p99.9 block time <= 50 %.\n";
        if (! juce::File (juce::String::fromUTF8 (argv[2])).replaceWithText (report))
            std::printf ("could not write %s\n", argv[2]);
        return 0;
    }
    if (argc > 3 && std::string (argv[3]) == "ahead")
    {
        // ARCHITECTURE §11.13: the layer streams' frames ahead handed to the helpers between blocks,
        // against rendered at the end of each block on the audio thread (the same frames), run
        // alternately.
        report = "# K6: frames ahead on the helpers between blocks (generated)\n\n";
        report += "- " + (juce::SystemStats::getCpuModel() + ", " + juce::SystemStats::getOperatingSystemName() + ", "
                          + juce::Time::getCurrentTime().toString (true, true)).toStdString() + "\n";
        report += "- As the stage 3 table (a note every 250 ms for 6 s, real-time pace, medians of 3 runs), two helpers. Ahead: the\n"
                  "  next piece's frames to the helpers at the end of each block (default); inline: rendered there on the audio thread.\n\n";
        report += "| shape | block | settings | frames ahead | mean % | p99.9 % | max % | notes | late | worst late ms |\n"
                  "|---:|---:|---|---|---:|---:|---:|---:|---:|---:|\n";
        std::printf ("%s", report.c_str());
        const Stage3 heavy[] { { "Modern (default)" }, { "A/B 50 %", false, false, true }, { "random steps 2", false, false, false, 2 } };
        char line[256];
        for (float shape : { 0.3f, 0.5f })
            for (int block : { 64, 256 })
                for (const auto& config : heavy)
                {
                    std::vector<Result> runs[2];
                    std::size_t bytes = 0;
                    for (int r = 0; r < repeats; ++r)
                        for (int on = 1; on >= 0; --on)
                            runs[on].push_back (runStage3 (asset, layouts, &two, shape, block, 6.0, config, bytes, on == 1));
                    for (int on = 1; on >= 0; --on)
                    {
                        const Result res = medianOf (runs[on]);
                        std::snprintf (line, sizeof line, "| %.1f | %d | %s | %s | %.2f | %.1f | %.1f | %d | %d | %.1f |\n", shape, block, config.name,
                                       on == 1 ? "helpers" : "inline", res.meanPercent, res.p999Percent, res.maxPercent, res.notes, res.late,
                                       res.worstLateMs);
                        report += line;
                        std::fputs (line, stdout);
                        std::fflush (stdout);
                    }
                }
        if (! juce::File (juce::String::fromUTF8 (argv[2])).replaceWithText (report))
            std::printf ("could not write %s\n", argv[2]);
        return 0;
    }
    if (argc > 3 && std::string (argv[3]) == "fills")
    {
        // (argv[4]: the share of a call the audio thread may use to help with the fills; default the instrument's)
        const double helpShare = argc > 4 ? std::atof (argv[4]) : -1.0;
        // The note-on fills in real time: from handing them out to the last one done, against
        // the helpers' time on them (two helpers busy all along would take half of it).
        report = "# K6: note-on fills in real time (generated)\n\n";
        report += "- " + (juce::SystemStats::getCpuModel() + ", " + juce::SystemStats::getOperatingSystemName() + ", "
                          + juce::Time::getCurrentTime().toString (true, true)).toStdString() + "\n";
        report += "- As the stage 3 table (a note every 250 ms for 6 s, real-time pace, medians of 3 runs), two helpers. Fill: from\n"
                  "  handing the fills out to the last done (mean, longest), and the time spent on them (mean); due within 5.3 ms.\n";
        report += helpShare >= 0.0 ? "- Help share " + std::to_string (helpShare) + ".\n\n" : std::string ("\n");
        report += "| shape | block | settings | mean % | p99.9 % | notes | late | worst late ms | fill ms | longest fill ms | fill work ms | longest wait ms | slow waits |\n"
                  "|---:|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|\n";
        std::printf ("%s", report.c_str());
        const Stage3 heavy[] { { "Modern (default)" }, { "A/B 50 %", false, false, true }, { "random steps 2", false, false, false, 2 } };
        char line[256];
        for (float shape : { 0.4f, 0.5f })
            for (int block : { 64, 256 })
                for (const auto& config : heavy)
                {
                    std::vector<Result> runs;
                    std::size_t bytes = 0;
                    for (int r = 0; r < repeats; ++r)
                        runs.push_back (runStage3 (asset, layouts, &two, shape, block, 6.0, config, bytes, true, helpShare));
                    const Result res = medianOf (runs);
                    std::snprintf (line, sizeof line, "| %.1f | %d | %s | %.2f | %.1f | %d | %d | %.1f | %.2f | %.2f | %.2f | %.2f | %d |\n", shape,
                                   block, config.name, res.meanPercent, res.p999Percent, res.notes, res.late, res.worstLateMs, res.fillWallMs,
                                   res.worstFillWallMs, res.fillWorkMs, res.longestWaitMs, res.slowWaits);
                    report += line;
                    std::fputs (line, stdout);
                    std::fflush (stdout);
                }
        if (! juce::File (juce::String::fromUTF8 (argv[2])).replaceWithText (report))
            std::printf ("could not write %s\n", argv[2]);
        return 0;
    }
    if (argc > 3 && std::string (argv[3]) == "particle")
    {
        // Stage 5d: the particle stage's cost (the prism's copies are streams of their own), the
        // settings in turn, as the placement's table.
        report = "# K6: the particle stage's cost (stage 5d, generated)\n\n";
        report += "- " + (juce::SystemStats::getCpuModel() + ", " + juce::SystemStats::getOperatingSystemName() + ", "
                          + juce::Time::getCurrentTime().toString (true, true)).toStdString() + "\n";
        report += "- As the stage 3 table (a note every 250 ms for 6 s, real-time pace, two helpers, medians of 3 runs, the settings in\n"
                  "  turn). Every layer: prism at amount 0.5; dispersion 200 ms random; orbit 0.8 with Doppler. Memory: the voices.\n\n";
        report += "| shape | block | settings | mean % | p99.9 % | max % | notes | late | voices MB |\n"
                  "|---:|---:|---|---:|---:|---:|---:|---:|---:|\n";
        std::printf ("%s", report.c_str());
        Stage3 set[5] { { "Modern (default)" }, { "dispersion 200 ms" }, { "orbit + Doppler" }, { "prism 3rd + 5th" }, { "prism 3rd + 5th + 8ve" } };
        set[1].disperse = true;
        set[2].doppler = true;
        set[3].prism = gss::PrismChord::thirdFifth;
        set[4].prism = gss::PrismChord::thirdFifthOctave;
        char line[256];
        for (float shape : { 0.3f, 0.5f, 0.8f })
            for (int block : { 64, 256 })
            {
                std::vector<Result> runs[5];
                std::size_t bytes[5] {};
                for (int r = 0; r < repeats; ++r)
                    for (int c = 0; c < 5; ++c)
                        runs[c].push_back (runStage3 (asset, layouts, &two, shape, block, 6.0, set[c], bytes[c]));
                for (int c = 0; c < 5; ++c)
                {
                    const Result res = medianOf (runs[c]);
                    std::snprintf (line, sizeof line, "| %.1f | %d | %s | %.2f | %.1f | %.1f | %d | %d | %.0f |\n", shape, block, set[c].name, res.meanPercent,
                                   res.p999Percent, res.maxPercent, res.notes, res.late, static_cast<double> (bytes[c]) / 1.0e6);
                    report += line;
                    std::fputs (line, stdout);
                    std::fflush (stdout);
                }
            }
        if (! juce::File (juce::String::fromUTF8 (argv[2])).replaceWithText (report))
            std::printf ("could not write %s\n", argv[2]);
        return 0;
    }
    if (argc > 3 && std::string (argv[3]) == "glitch")
    {
        // 2026-11-09: the per-grain glitches' cost (each on every layer at its default chance; all
        // three; all three on the attacks too), the settings in turn, as the particle stage's table.
        report = "# K6: the per-grain glitches' cost (2026-11-09, generated)\n\n";
        report += "- " + (juce::SystemStats::getCpuModel() + ", " + juce::SystemStats::getOperatingSystemName() + ", "
                          + juce::Time::getCurrentTime().toString (true, true)).toStdString() + "\n";
        report += "- As the stage 3 table (a note every 250 ms for 6 s, real-time pace, two helpers, medians of 3 runs, the settings in\n"
                  "  turn). Every layer: ratchet 30 %, crush 40 %, zip 45 %, jump 35 % (the defaults), alone and together.\n\n";
        report += "| shape | block | settings | mean % | p99.9 % | max % | notes | late | grains moved |\n"
                  "|---:|---:|---|---:|---:|---:|---:|---:|---:|\n";
        std::printf ("%s", report.c_str());
        Stage3 set[10] { { "Modern (default)" }, { "ratchet 30 %" }, { "crush 40 %" }, { "zip 45 %" }, { "jump 35 %" }, { "all four" }, { "all four, attacks too" },
                          { "well: sink" }, { "well: black hole" }, { "well: fall in key" } };
        set[1].glitch.ratchet = 0.3f;
        set[2].glitch.crush = 0.4f;
        set[3].glitch.zip = 0.45f;
        set[4].glitch.jump = 0.35f;
        set[5].glitch = { 0.3f, 0.4f, 0.45f, 0.35f };
        set[6].glitch = set[5].glitch;
        set[6].glitchAttacks = true;
        for (int w = 7; w < 10; ++w)  // (the well over every layer: amount 1, at the centre, size 1)
        {
            set[w].well = { 1.0f, 0.0f, 0.0f, 1.0f, static_cast<gss::WellMode> (w - 7) };
        }
        char line[256];
        for (float shape : { 0.3f, 0.5f })
            for (int block : { 64, 256 })
            {
                std::vector<Result> runs[10];
                std::size_t bytes[10] {};
                for (int r = 0; r < repeats; ++r)
                    for (int c = 0; c < 10; ++c)
                        runs[c].push_back (runStage3 (asset, layouts, &two, shape, block, 6.0, set[c], bytes[c]));
                for (int c = 0; c < 10; ++c)
                {
                    const Result res = medianOf (runs[c]);
                    std::snprintf (line, sizeof line, "| %.1f | %d | %s | %.2f | %.1f | %.1f | %d | %d | %d |\n", shape, block, set[c].name, res.meanPercent,
                                   res.p999Percent, res.maxPercent, res.notes, res.late, res.displaced);
                    report += line;
                    std::fputs (line, stdout);
                    std::fflush (stdout);
                }
            }
        if (! juce::File (juce::String::fromUTF8 (argv[2])).replaceWithText (report))
            std::printf ("could not write %s\n", argv[2]);
        return 0;
    }
    if (argc > 3 && std::string (argv[3]) == "place")
    {
        // Stage 5a: the cost of placement (each grain's matrix, the dark path, the tiles' mixing),
        // the same settings with and without, runs alternating.
        report = "# K6: placement's cost (stage 5a, generated)\n\n";
        report += "- " + (juce::SystemStats::getCpuModel() + ", " + juce::SystemStats::getOperatingSystemName() + ", "
                          + juce::Time::getCurrentTime().toString (true, true)).toStdString() + "\n";
        report += "- As the stage 3 table (a note every 250 ms for 6 s, real-time pace, two helpers, medians of 3 runs, the two\n"
                  "  settings alternating). Placed: the layers' clouds from left to right, a quarter apart in depth, spread 0.5.\n\n";
        report += "| shape | block | settings | mean % | p99.9 % | max % | notes | late |\n"
                  "|---:|---:|---|---:|---:|---:|---:|---:|\n";
        std::printf ("%s", report.c_str());
        const Stage3 pair[] { { "Modern (default)" }, { "placed", false, false, false, 0, true }, { "A/B 50 %", false, false, true },
                              { "A/B 50 %, placed", false, false, true, 0, true } };
        char line[256];
        for (float shape : { 0.3f, 0.5f, 0.8f })
            for (int block : { 64, 256 })
            {
                std::vector<Result> runs[4];
                for (int r = 0; r < repeats; ++r)
                    for (int c = 0; c < 4; ++c)
                    {
                        std::size_t bytes = 0;
                        runs[c].push_back (runStage3 (asset, layouts, &two, shape, block, 6.0, pair[c], bytes));
                    }
                for (int c = 0; c < 4; ++c)
                {
                    const Result res = medianOf (runs[c]);
                    std::snprintf (line, sizeof line, "| %.1f | %d | %s | %.2f | %.1f | %.1f | %d | %d |\n", shape, block, pair[c].name, res.meanPercent,
                                   res.p999Percent, res.maxPercent, res.notes, res.late);
                    report += line;
                    std::fputs (line, stdout);
                    std::fflush (stdout);
                }
            }
        if (! juce::File (juce::String::fromUTF8 (argv[2])).replaceWithText (report))
            std::printf ("could not write %s\n", argv[2]);
        return 0;
    }
    if (argc > 3 && std::string (argv[3]) == "stage3")
    {
        report = "# K6 / K8 instrument: stage 3's heavier settings (S3-4 .. S3-6, generated)\n\n";
        report += "- " + (juce::SystemStats::getCpuModel() + ", " + juce::SystemStats::getOperatingSystemName() + ", "
                          + juce::Time::getCurrentTime().toString (true, true)).toStdString() + "\n";
        report += "- As the main table (a note every 250 ms for 6 s, real-time pace, block 256, two helpers, medians of 3 runs). Classic\n"
                  "  curves: offset tilt 0.5, speed 0.3, volume 0.5. A/B: B the same sample at 50 %. Random steps: each grain and tile\n"
                  "  up to 1 / 2 scale steps up or down. Memory: the instrument's voices (the 180 s asset apart, as K8).\n\n";
        report += "| shape | settings | mean % | p99.9 % | max % | notes | late | worst late ms | voices MB |\n"
                  "|---:|---|---:|---:|---:|---:|---:|---:|---:|\n";
        std::printf ("%s", report.c_str());
        const Stage3 configs3[] { { "Modern (default)" }, { "Classic, flat", true }, { "Classic, curves", true, true },
                                  { "A/B 50 %", false, false, true }, { "random steps 1", false, false, false, 1 },
                                  { "random steps 2", false, false, false, 2 } };
        char line[256];
        for (float shape : { 0.3f, 0.5f, 1.0f })
        {
            std::vector<Result> runs[6];
            std::size_t bytes[6] {};
            for (int r = 0; r < repeats; ++r)
                for (int c = 0; c < 6; ++c)
                    runs[c].push_back (runStage3 (asset, layouts, &two, shape, 256, 6.0, configs3[c], bytes[c]));
            for (int c = 0; c < 6; ++c)
            {
                const Result res = medianOf (runs[c]);
                std::snprintf (line, sizeof line, "| %.1f | %s | %.2f | %.1f | %.1f | %d | %d | %.1f | %.0f |\n", shape, configs3[c].name, res.meanPercent,
                               res.p999Percent, res.maxPercent, res.notes, res.late, res.worstLateMs, static_cast<double> (bytes[c]) / 1e6);
                report += line;
                std::fputs (line, stdout);
                std::fflush (stdout);
            }
        }
        report += "\nK6 pass line: mean <= 30 % of a core on the reference machine (about 1.7x this one); p99.9 block time <= 50 %.\n";
        report += "Asset (180 s): " + std::to_string (static_cast<int> (asset.bytes() / 1000000)) + " MB.\n";
        if (! juce::File (juce::String::fromUTF8 (argv[2])).replaceWithText (report))
            std::printf ("could not write %s\n", argv[2]);
        return 0;
    }
    if (argc > 3 && std::string (argv[3]) == "live")
    {
        report = "# K6 instrument: controls turned while notes sound (stage 3, second batch, generated)\n\n";
        report += "- " + (juce::SystemStats::getCpuModel() + ", " + juce::SystemStats::getOperatingSystemName() + ", "
                          + juce::Time::getCurrentTime().toString (true, true)).toStdString() + "\n";
        report += "- As the main table (a note every 250 ms for 6 s, real-time pace, medians of 3 runs). Swept: speed, spray, density,\n"
                  "  grain length, snap strength and the layers' volumes set again every block (carried onto the sounding note);\n"
                  "  scrubbed: the same and Position moving too (the note started again on a new voice, every 40 ms at most).\n\n";
        report += "| shape | block | helpers | controls | mean % | p99.9 % | max % | notes | restarts | late | worst late ms |\n"
                  "|---:|---:|---:|---|---:|---:|---:|---:|---:|---:|---:|\n";
        std::printf ("%s", report.c_str());
        const Config pair[2] = { { 64, &two, 2, true }, { 256, &two, 2, true } };
        const char* names[3] = { "still", "swept", "scrubbed" };
        char line[256];
        for (float shape : { 0.0f, 0.3f, 0.4f, 0.5f, 0.6f, 1.0f })
        {
            std::vector<Result> runs[3][2];
            for (int r = 0; r < repeats; ++r)
                for (int a = 0; a < 3; ++a)
                    for (int c = 0; c < 2; ++c)
                        runs[a][c].push_back (run (asset, layouts, pair[c].workers, shape, pair[c].block, 6.0, true, false, a));
            for (int c = 0; c < 2; ++c)
                for (int a = 0; a < 3; ++a)
                {
                    const Result res = medianOf (runs[a][c]);
                    std::snprintf (line, sizeof line, "| %.1f | %d | %d | %s | %.2f | %.1f | %.1f | %d | %d | %d | %.1f |\n", shape, pair[c].block,
                                   pair[c].helpers, names[a], res.meanPercent, res.p999Percent, res.maxPercent, res.notes, res.restarts, res.late,
                                   res.worstLateMs);
                    report += line;
                    std::fputs (line, stdout);
                    std::fflush (stdout);
                }
        }
        report += "\nK6 pass line: mean <= 30 % of a core on the reference machine (about 1.7x this one); p99.9 block time <= 50 %.\n";
        if (! juce::File (juce::String::fromUTF8 (argv[2])).replaceWithText (report))
            std::printf ("could not write %s\n", argv[2]);
        return 0;
    }
    if (argc > 3 && std::string (argv[3]) == "assets")
    {
        gss::AssetBuildOptions wholeOptions;
        wholeOptions.splitTransients = false;
        const gss::SlotAsset whole = gss::buildSlotAsset (channels, 2, total, sr, gss::Key { 9, gss::Mode::major }, wholeOptions);
        const gss::SlotAsset* both[2] = { &asset, &whole };
        const char* names[2] = { "transients apart", "whole input" };
        report = "# K6 instrument: asset with the transients apart vs the whole input (generated)\n\n";
        char line[256];
        for (int a = 0; a < 2; ++a)
        {
            std::snprintf (line, sizeof line, "- %s: %.1f regions per frame on average, at most %d\n", names[a],
                           static_cast<double> (both[a]->regionLo.size()) / both[a]->numFrames, both[a]->maxRegionsPerFrame);
            report += line;
        }
        report += "\n| shape | block | helpers | asset | mean % | p99.9 % | max % | notes | late | worst late ms |\n"
                  "|---:|---:|---:|---|---:|---:|---:|---:|---:|---:|\n";
        std::printf ("%s", report.c_str());
        const Config pair[2] = { { 256, nullptr, 0, true }, { 256, &two, 2, true } };
        for (float shape : { 0.4f, 0.5f })
        {
            std::vector<Result> runs[2][2];
            for (int r = 0; r < repeats; ++r)
                for (int a = 0; a < 2; ++a)
                    for (int c = 0; c < 2; ++c)
                        runs[a][c].push_back (run (*both[a], layouts, pair[c].workers, shape, pair[c].block, 6.0, true));
            for (int c = 0; c < 2; ++c)
                for (int a = 0; a < 2; ++a)
                {
                    const Result res = medianOf (runs[a][c]);
                    std::snprintf (line, sizeof line, "| %.1f | %d | %d | %s | %.2f | %.1f | %.1f | %d | %d | %.1f |\n", shape, pair[c].block,
                                   pair[c].helpers, names[a], res.meanPercent, res.p999Percent, res.maxPercent, res.notes, res.late, res.worstLateMs);
                    report += line;
                    std::fputs (line, stdout);
                    std::fflush (stdout);
                }
        }
        if (! juce::File (juce::String::fromUTF8 (argv[2])).replaceWithText (report))
            std::printf ("could not write %s\n", argv[2]);
        return 0;
    }
    for (float shape : shapes)
    {
        std::vector<std::vector<Result>> runs (configs.size());
        for (int rep = 0; rep < repeats; ++rep)
            for (std::size_t c = 0; c < configs.size(); ++c)
                runs[c].push_back (run (asset, layouts, configs[c].workers, shape, configs[c].block, 6.0, configs[c].ahead));
        for (std::size_t c = 0; c < configs.size(); ++c)
        {
            const Result r = medianOf (runs[c]);
            char line[256];
            std::snprintf (line, sizeof line, "| %.1f | %d | %d%s | %.2f | %.1f | %.1f | %d | %d | %.1f | %d |\n", shape, configs[c].block,
                           configs[c].helpers, configs[c].ahead ? "" : " (no frame ahead)", r.meanPercent, r.p999Percent, r.maxPercent, r.notes,
                           r.late, r.worstLateMs, r.displaced);
            report += line;
            std::fputs (line, stdout);
            std::fflush (stdout);
        }
    }
    if (quick)
        report += "\n(quick: one run a line, not the median of three.)\n";
    report += "\nK6 pass line: mean <= 30 % of a core on the reference machine (about 1.7x this one); p99.9 block time <= 50 %.\n";
    if (argc > 2 && ! juce::File (juce::String::fromUTF8 (argv[2])).replaceWithText (report))
        std::printf ("could not write %s\n", argv[2]);
    return 0;
}
