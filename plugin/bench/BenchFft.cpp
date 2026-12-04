// K1: real FFT cost, forward + inverse, for the sizes the engine uses.
// Compares pffft (packed and ordered layouts, via gss::dsp::RealFft) with juce::dsp::FFT,
// which on Windows without Intel IPP falls back to its portable implementation.
//
// Output: a Markdown table on stdout, and a generated results file when a path is given
// (hand-written notes go in a separate file so a re-run does not erase them).

#include "core/dsp/RealFft.h"

#include <juce_core/juce_core.h>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <functional>
#include <random>
#include <string>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;

struct Timing
{
    double median = 0.0, p99 = 0.0;
};

// Warms up for 100 ms (clock ramp-up, caches), then times `rounds` rounds of `callsPerRound`
// calls; reports the median and 99th percentile of the mean time per call, in microseconds.
// Hot-cache numbers: the same buffers are reused, as an engine's per-voice buffers would be.
Timing timeMicros (const std::function<void()>& fn, int callsPerRound, int rounds = 41)
{
    const auto warmEnd = Clock::now() + std::chrono::milliseconds (100);
    while (Clock::now() < warmEnd)
        fn();
    std::vector<double> samples;
    samples.reserve (static_cast<std::size_t> (rounds));
    for (int r = 0; r < rounds; ++r)
    {
        const auto t0 = Clock::now();
        for (int i = 0; i < callsPerRound; ++i)
            fn();
        const auto t1 = Clock::now();
        samples.push_back (std::chrono::duration<double, std::micro> (t1 - t0).count() / callsPerRound);
    }
    std::sort (samples.begin(), samples.end());
    return { samples[samples.size() / 2], samples[static_cast<std::size_t> (0.99 * static_cast<double> (samples.size() - 1))] };
}

volatile float sink = 0.0f;  // keeps the optimiser from removing the work

struct Row
{
    int n = 0;
    Timing packed, ordered, juceFft;
    double roundTripError = 0.0;
};

Row measure (int n)
{
    std::mt19937 rng (1234);
    std::uniform_real_distribution<float> dist (-1.0f, 1.0f);
    gss::dsp::AlignedBuffer input (static_cast<std::size_t> (n)), packed (static_cast<std::size_t> (n)),
        back (static_cast<std::size_t> (n));
    for (std::size_t i = 0; i < input.size(); ++i)
        input[i] = dist (rng);

    gss::dsp::RealFft fft (n);
    std::vector<std::complex<float>> spectrum (static_cast<std::size_t> (fft.numBins()));

    Row row;
    row.n = n;
    const int calls = std::max (20, 2'000'000 / n);
    row.packed = timeMicros ([&] {
        fft.forwardPacked (input.data(), packed.data());
        fft.inversePacked (packed.data(), back.data());
        sink = sink + back[7];
    }, calls);
    row.ordered = timeMicros ([&] {
        fft.forward (input.data(), spectrum.data());
        fft.inverse (spectrum.data(), back.data());
        sink = sink + back[7];
    }, calls);

    fft.forward (input.data(), spectrum.data());
    fft.inverse (spectrum.data(), back.data());
    for (std::size_t i = 0; i < input.size(); ++i)
        row.roundTripError = std::max (row.roundTripError, static_cast<double> (std::abs (back[i] - input[i])));

    // juce::dsp::FFT works in place on 2n floats.
    const int order = static_cast<int> (std::lround (std::log2 (n)));
    juce::dsp::FFT juceFft (order);
    std::vector<float> juceBuffer (static_cast<std::size_t> (2 * n));
    row.juceFft = timeMicros ([&] {
        std::copy (input.data(), input.data() + n, juceBuffer.begin());
        juceFft.performRealOnlyForwardTransform (juceBuffer.data(), true);
        juceFft.performRealOnlyInverseTransform (juceBuffer.data());
        sink = sink + juceBuffer[7];
    }, std::max (5, calls / 4));
    return row;
}
} // namespace

int main (int argc, char** argv)
{
    std::string table = "| N | pffft packed us (median / p99) | pffft ordered us | juce::dsp::FFT us | round-trip max error |\n"
                        "|---:|---:|---:|---:|---:|\n";
    for (int n : { 2048, 4096, 8192, 16384 })
    {
        const Row r = measure (n);
        char line[256];
        std::snprintf (line, sizeof line, "| %d | %.2f / %.2f | %.2f / %.2f | %.1f / %.1f | %.2e |\n", r.n,
                       r.packed.median, r.packed.p99, r.ordered.median, r.ordered.p99, r.juceFft.median,
                       r.juceFft.p99, r.roundTripError);
        table += line;
        std::fputs (line, stdout);
        std::fflush (stdout);
    }
    const juce::String machine = juce::SystemStats::getCpuModel() + ", "
                               + juce::String (juce::SystemStats::getNumPhysicalCpus()) + " cores, "
                               + juce::SystemStats::getOperatingSystemName();
    std::printf ("\nForward + inverse per call; 41 rounds after a 100 ms warm-up. K1 pass line: 8192 <= 30 us.\n%s\n",
                 machine.toRawUTF8());
    if (argc > 1)
    {
        const juce::File out (juce::String::fromUTF8 (argv[1]));
        out.getParentDirectory().createDirectory();
        const bool ok = out.replaceWithText ("# K1 real FFT, forward + inverse (generated)\n\n- " + machine + "\n- "
                                             + juce::Time::getCurrentTime().toString (true, true) + "\n\n"
                                             + juce::String (table)
                                             + "\nHot-cache timing, 41 rounds after a 100 ms warm-up. K1 pass line: 8192 <= 30 us.\n");
        if (! ok)
            std::printf ("could not write %s\n", argv[1]);
    }
    return 0;
}
