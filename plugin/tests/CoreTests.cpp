// Core tests without a framework: each check prints on failure; exit code 1 on any failure.
// Scale expectations come from the Python prototype: a few hand-picked cases plus full
// reference tables in tests/golden (regenerate with tests/golden/make_golden.py).

#include "core/Scale.h"
#include "core/asset/AssetFile.h"
#include "core/asset/KeyDetect.h"
#include "core/asset/Nmf.h"
#include "core/asset/Parallel.h"
#include "core/asset/SlotAsset.h"
#include "core/asset/Transients.h"
#include "core/dsp/BrickwallLimiter.h"
#include "core/dsp/FastMath.h"
#include "core/dsp/Glass.h"
#include "core/dsp/GlassTypes.h"
#include "core/dsp/Half.h"
#include "core/dsp/Fog.h"
#include "core/dsp/RealFft.h"
#include "core/dsp/Simd4.h"
#include "core/dsp/Strings.h"
#include "core/engine/GrainEngine.h"
#include "core/engine/Glitch.h"
#include "core/engine/LayerStream.h"
#include "core/engine/TileEngine.h"
#include "core/engine/TimeBands.h"
#include "core/engine/TimeVoice.h"
#include "core/engine/TransientStream.h"
#include "core/engine/Instrument.h"
#include "core/engine/RealtimeWorkers.h"
#include "core/engine/SpaceScenes.h"
#include "shell/CpuGate.h"

#include <pffft.h>

#include <algorithm>
#include <functional>
#include <atomic>
#include <chrono>
#include <thread>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#ifndef GSS_TEST_DATA_DIR
  #define GSS_TEST_DATA_DIR "tests/golden"
#endif

namespace
{
int failures = 0;

void check (bool ok, const char* what, int line)
{
    if (! ok)
    {
        std::printf ("FAIL line %d: %s\n", line, what);
        ++failures;
    }
}

#define CHECK(expr) check ((expr), #expr, __LINE__)

void testSnap()
{
    const gss::Key a { 9, gss::Mode::major };
    CHECK (gss::snapMidi (69.45, a) == 69);
    CHECK (gss::snapMidi (69.6, a) == 69);
    CHECK (gss::snapMidi (70.5, a) == 71);
    CHECK (gss::snapMidi (61.5, a) == 61);  // C# / D tie: C# is in the tonic triad
    CHECK (gss::snapMidi (62.5, a) == 62);
    CHECK (gss::snapMidi (66.5, a) == 66);
    CHECK (gss::snapMidi (58.0, a) == 57);  // A# halfway between A and B: A (triad)
    const gss::Key cMinor { 0, gss::Mode::minor };
    CHECK (gss::snapMidi (64.5, cMinor) == 65);
    // Non-finite input falls back to the tonic nearest middle C.
    CHECK (gss::snapMidi (std::numeric_limits<double>::quiet_NaN(), a) == 69);
    CHECK (gss::snapMidi (std::numeric_limits<double>::infinity(), a) == 69);
    // An out-of-range mode value behaves as major.
    const gss::Key bad { 9, static_cast<gss::Mode> (200) };
    CHECK (gss::snapMidi (70.5, bad) == 71);
}

void testSteps()
{
    const gss::Key a { 9, gss::Mode::major };
    const int notes[] { 57, 61, 64, 69, 56, 60, 58, 70, 45 };
    const int steps[] { 0, 2, 4, 7, -1, 2, 0, 7, -7 };
    for (int i = 0; i < 9; ++i)
        CHECK (gss::midiToScaleSteps (notes[i], 57, a) == steps[i]);
    CHECK (gss::midiToScaleSteps (61.9, 57, a) == 3);  // fractional pitch snaps to D (62)
    const gss::Key cMinor { 0, gss::Mode::minor };
    CHECK (gss::midiToScaleSteps (67, 60, cMinor) == 4);
}

void testShift()
{
    const gss::Key a { 9, gss::Mode::major };
    CHECK (gss::diatonicShiftSemitones (9, 2, a) == 4);
    CHECK (gss::diatonicShiftSemitones (1, 2, a) == 3);
    CHECK (gss::diatonicShiftSemitones (4, 4, a) == 7);
    CHECK (gss::diatonicShiftSemitones (8, 1, a) == 1);
    CHECK (gss::diatonicShiftSemitones (9, -1, a) == -1);
    CHECK (gss::diatonicShiftSemitones (2, 3, a) == 6);
    CHECK (gss::diatonicShiftSemitones (9, 7, a) == 12);
    const gss::Key cMinor { 0, gss::Mode::minor };
    CHECK (gss::diatonicShiftSemitones (3, 2, cMinor) == 4);
}

// Compares against the prototype's tables for all keys and modes; returns rows checked.
int testGolden()
{
    const std::string dir = GSS_TEST_DATA_DIR;
    int rows = 0;
    {
        std::ifstream in (dir + "/scale_snap.txt");
        CHECK (in.good());
        int root, mode, expected;
        double tie, midi;
        while (in >> root >> mode >> tie >> midi >> expected)
        {
            const gss::Key key { root, static_cast<gss::Mode> (mode) };
            const int got = gss::snapMidi (midi, key, tie);
            if (got != expected)
            {
                std::printf ("snap mismatch: root %d mode %d tie %g midi %g expected %d got %d\n", root,
                             mode, tie, midi, expected, got);
                ++failures;
            }
            ++rows;
        }
    }
    {
        std::ifstream in (dir + "/scale_steps.txt");
        CHECK (in.good());
        int root, mode, rootMidi, expected;
        double note;
        while (in >> root >> mode >> rootMidi >> note >> expected)
        {
            const gss::Key key { root, static_cast<gss::Mode> (mode) };
            CHECK (gss::midiToScaleSteps (note, rootMidi, key) == expected);
            ++rows;
        }
    }
    {
        std::ifstream in (dir + "/scale_shift.txt");
        CHECK (in.good());
        int root, mode, pc, steps, expected;
        while (in >> root >> mode >> pc >> steps >> expected)
        {
            const gss::Key key { root, static_cast<gss::Mode> (mode) };
            CHECK (gss::diatonicShiftSemitones (pc, steps, key) == expected);
            ++rows;
        }
    }
    CHECK (rows > 80000);
    return rows;
}

double maxError (const float* a, const float* b, int n)
{
    double err = 0.0;
    for (int i = 0; i < n; ++i)
        err = std::fmax (err, std::abs (static_cast<double> (a[i]) - b[i]));
    return err;
}

void testRealFft()
{
#if defined(__x86_64__) || defined(_M_X64) || defined(__aarch64__) || defined(_M_ARM64)
    CHECK (pffft_simd_size() == 4);  // SSE / NEON, not the scalar fallback
#endif
    // Against a direct DFT on a small size.
    const int n = 64;
    std::vector<float> x (n);
    for (int i = 0; i < n; ++i)
        x[static_cast<std::size_t> (i)] = std::sin (0.3f * static_cast<float> (i)) + 0.25f * std::cos (1.7f * static_cast<float> (i) + 0.4f);
    gss::dsp::RealFft fft (n);
    std::vector<std::complex<float>> spec (static_cast<std::size_t> (fft.numBins()));
    fft.forward (x.data(), spec.data());
    double worst = 0.0;
    for (int k = 0; k <= n / 2; ++k)
    {
        std::complex<double> ref;
        for (int i = 0; i < n; ++i)
            ref += static_cast<double> (x[static_cast<std::size_t> (i)])
                 * std::polar (1.0, -2.0 * 3.14159265358979323846 * k * i / n);
        worst = std::fmax (worst, std::abs (ref - std::complex<double> (spec[static_cast<std::size_t> (k)])));
    }
    CHECK (worst < 1e-4);
    CHECK (spec[0].imag() == 0.0f && spec[n / 2].imag() == 0.0f);

    // Engine size, aligned and deliberately misaligned buffers (offsets of 1 and 3 floats).
    const int big = 8192;
    gss::dsp::RealFft fft8 (big);
    gss::dsp::AlignedBuffer y (static_cast<std::size_t> (big) + 8), back (static_cast<std::size_t> (big) + 8);
    for (int i = 0; i < big + 8; ++i)
        y[static_cast<std::size_t> (i)] = std::sin (0.00001f * static_cast<float> (i) * static_cast<float> (i));
    std::vector<std::complex<float>> s2 (static_cast<std::size_t> (fft8.numBins()));
    std::vector<float> packed (static_cast<std::size_t> (big) + 4);
    for (int offset : { 0, 1, 3 })
    {
        fft8.forward (y.data() + offset, s2.data());
        fft8.inverse (s2.data(), back.data() + offset);
        CHECK (maxError (back.data() + offset, y.data() + offset, big) < 1e-5);

        fft8.forwardPacked (y.data() + offset, packed.data() + 1);
        fft8.inversePacked (packed.data() + 1, back.data() + offset);
        CHECK (maxError (back.data() + offset, y.data() + offset, big) < 1e-5);
    }

    // The imaginary parts of DC and Nyquist are ignored by inverse().
    fft8.forward (y.data(), s2.data());
    s2[0] = { s2[0].real(), 123.0f };
    s2[static_cast<std::size_t> (big / 2)] = { s2[static_cast<std::size_t> (big / 2)].real(), -55.0f };
    fft8.inverse (s2.data(), back.data());
    CHECK (maxError (back.data(), y.data(), big) < 1e-5);

    bool threw = false;
    try { gss::dsp::RealFft bad (100); } catch (const std::exception&) { threw = true; }
    CHECK (threw);
}

void testHalf()
{
    const float values[] { 0.0f, 1.0f, -2.5f, 0.333333f, 65504.0f, 6.1e-5f, 1e-7f, -1e-3f };
    for (float v : values)
    {
        const float back = gss::dsp::halfToFloat (gss::dsp::floatToHalf (v));
        CHECK (std::abs (back - v) <= std::abs (v) * 1e-3f + 1e-7f);
    }
    gss::dsp::half eight[8];
    float out[8];
    for (int i = 0; i < 8; ++i)
        eight[i] = gss::dsp::floatToHalf (static_cast<float> (i) * 0.5f - 1.0f);
    gss::dsp::halfToFloat8 (eight, out);
    for (int i = 0; i < 8; ++i)
        CHECK (out[i] == static_cast<float> (i) * 0.5f - 1.0f);

    // The processor's own conversions (F16C on x86, arm64's; the build's, whichever it has) against
    // the portable path (2026-11-16, before arm64's were first used).
    // Every half that is a number: to the very same float.
    int halvesOff = 0;
    for (std::uint32_t h = 0; h < 65536u; ++h)
    {
        if ((h & 0x7c00u) == 0x7c00u && (h & 0x3ffu) != 0)  // (not a number: no one value to compare)
            continue;
        const float fast = gss::dsp::halfToFloat (static_cast<gss::dsp::half> (h)), portable = gss::dsp::halfToFloatPortable (static_cast<gss::dsp::half> (h));
        halvesOff += std::memcmp (&fast, &portable, sizeof fast) != 0 ? 1 : 0;
    }
    // Floats over the halves' whole range and beyond it both ways: the same half, or the one beside
    // it where the float lies exactly between two (ties: the portable path up, the processors to
    // the even one); and whichever it is, no further from the float than the other.
    std::mt19937 rng (16);
    std::uniform_real_distribution<float> exponent (-30.0f, 18.0f), sign (-1.0f, 1.0f);
    int floatsOff = 0, ties = 0;
    for (int i = 0; i < 400000; ++i)
    {
        // (every fourth one a float that lies on the halves' grid or exactly between two of its points)
        float v = std::copysign (std::exp2 (exponent (rng)), sign (rng));
        if (i % 4 == 0)
            v = std::copysign (std::ldexp (static_cast<float> (2048 + (i / 4) % 2048) + 0.5f * static_cast<float> ((i / 8) % 2), -11 + (i / 9000) % 20 - 10), sign (rng));
        const gss::dsp::half fast = gss::dsp::floatToHalf (v), portable = gss::dsp::floatToHalfPortable (v);
        if (fast == portable)
            continue;
        const float a = gss::dsp::halfToFloatPortable (fast), b = gss::dsp::halfToFloatPortable (portable);
        const bool tie = std::abs (static_cast<int> (fast) - static_cast<int> (portable)) == 1 && std::abs (a - v) == std::abs (b - v);
        ties += tie ? 1 : 0;
        floatsOff += tie ? 0 : 1;
    }
    std::printf ("  half: the build's conversions against the portable ones: %d halves differ, %d floats differ (and %d ties went the other way)\n", halvesOff, floatsOff, ties);
    CHECK (halvesOff == 0 && floatsOff == 0);
    // Eight at once: as one by one.
    gss::dsp::half row[8] { 0x0001, 0x03ff, 0x0400, 0x3c00, 0xbc01, 0x7bff, 0x8000, 0x7c00 };
    float wide[8];
    gss::dsp::halfToFloat8 (row, wide);
    for (int i = 0; i < 8; ++i)
    {
        const float one = gss::dsp::halfToFloatPortable (row[i]);
        CHECK (std::memcmp (&wide[i], &one, sizeof one) == 0);
    }
}

void testFastExp2()
{
    double worst = 0.0;
    for (int i = -4000; i <= 4000; ++i)
    {
        const float x = static_cast<float> (i) * 0.0031f;
        const double exact = std::exp2 (static_cast<double> (x));
        worst = std::fmax (worst, std::abs (gss::dsp::fastExp2 (x) - exact) / exact);
    }
    CHECK (worst < 5e-7);
    CHECK (gss::dsp::fastExp2 (0.0f) == 1.0f);
    CHECK (std::isfinite (gss::dsp::fastExp2 (1e30f)) && gss::dsp::fastExp2 (-1e30f) > 0.0f);
#if GSS_HAVE_AVX2
    double worst8 = 0.0;
    for (int i = -4000; i <= 4000; i += 8)
    {
        float x[8], y[8];
        for (int k = 0; k < 8; ++k)
            x[k] = static_cast<float> (i + k) * 0.0031f;
        _mm256_storeu_ps (y, gss::dsp::fastExp2 (_mm256_loadu_ps (x)));
        for (int k = 0; k < 8; ++k)
        {
            const double exact = std::exp2 (static_cast<double> (x[k]));
            worst8 = std::fmax (worst8, std::abs (y[k] - exact) / exact);
        }
    }
    CHECK (worst8 < 5e-7);
#endif
}

// The eight-wide region moves equal the scalar ones and the double-precision formula, except
// within a hair of a rounding tie; also for short and misaligned arrays and saturation.
void testRegionDeltas()
{
    std::mt19937 rng (99);
    std::uniform_real_distribution<float> uni (0.0f, 1.0f);
    const int maxN = 4003;
    std::vector<float> hz (maxN + 1);
    std::vector<std::int8_t> pc (maxN + 1);
    std::vector<gss::dsp::half> corr (maxN + 1);
    for (std::size_t i = 0; i < hz.size(); ++i)
    {
        hz[i] = i % 97 == 0 ? 1.0e6f : 20.0f * std::pow (1000.0f, uni (rng));  // some saturate
        pc[i] = static_cast<std::int8_t> (static_cast<int> (uni (rng) * 13.0f) - 1);
        corr[i] = gss::dsp::floatToHalf (pc[i] < 0 ? 0.0f : 3.0f * uni (rng) - 1.5f);
    }
    const gss::Key a { 9, gss::Mode::major };
    const float invBinHz = 8192.0f / 44100.0f;
    int checked = 0, nearTies = 0;
    for (int steps : { 0, 3, -9, 14 })
    {
        float ratio[16];
        int shift[12];
        for (int p = 0; p < 12; ++p)
        {
            shift[p] = gss::diatonicShiftSemitones (p, steps, a);
            ratio[p] = static_cast<float> (std::exp2 (shift[p] / 12.0));
        }
        for (int p = 12; p < 16; ++p)
            ratio[p] = 1.0f;
        for (float strength : { 0.0f, 0.37f, 1.0f })
            for (int n : { 0, 1, 7, 8, 9, maxN })
                for (int offset : { 0, 1 })  // 1 = misaligned arrays
                {
                    std::vector<std::int16_t> fast (static_cast<std::size_t> (n) + 1, 7), ref (fast);
                    const std::size_t o = static_cast<std::size_t> (offset);
                    gss::computeRegionDeltas (hz.data() + o, pc.data() + o, corr.data() + o, n, ratio, strength, invBinHz, fast.data() + o);
                    gss::computeRegionDeltasScalar (hz.data() + o, pc.data() + o, corr.data() + o, n, ratio, strength, invBinHz, ref.data() + o);
                    if (offset == 1)
                        CHECK (fast[0] == 7 && ref[0] == 7);  // nothing written before the array
                    for (std::size_t i = o; i < o + static_cast<std::size_t> (n); ++i)
                    {
                        double semis = 0.0;
                        if (pc[i] >= 0)
                            semis = strength * static_cast<double> (gss::dsp::halfToFloat (corr[i])) + shift[pc[i]];
                        const double exact = std::clamp (hz[i] * (std::exp2 (semis / 12.0) - 1.0) * invBinHz, -32767.0, 32767.0);
                        const double frac = std::abs (exact) - std::floor (std::abs (exact));
                        const bool nearTie = std::abs (frac - 0.5) < 5e-3;
                        nearTies += nearTie;
                        ++checked;
                        if (nearTie)
                            CHECK (std::abs (fast[i] - std::nearbyint (exact)) <= 1 && std::abs (ref[i] - std::nearbyint (exact)) <= 1);
                        else if (fast[i] != std::nearbyint (exact) || ref[i] != std::nearbyint (exact))
                        {
                            std::printf ("delta mismatch: hz %g pc %d exact %.4f fast %d scalar %d\n", hz[i], pc[i], exact, fast[i], ref[i]);
                            ++failures;
                        }
                    }
                }
    }
    CHECK (checked > 90000 && nearTies < checked / 50);
}

// The eight-wide run mover equals the scalar one bit for bit (same order of additions, same
// winners) and a plain per-bin reference; lanes past a run's end and the padding stay untouched.
void testAccumulateRuns()
{
    std::mt19937 rng (5);
    std::uniform_real_distribution<float> uni (0.0f, 1.0f);
    const int numBins = 300, bandLo = 37, width = 150;
    for (int trial = 0; trial < 50; ++trial)
    {
        std::vector<float> tl (static_cast<std::size_t> (width) + 8), tr (tl.size());
        for (std::size_t i = 0; i < tl.size(); ++i)
        {
            const bool stale = i >= static_cast<std::size_t> (width);  // past the band: must never be read into the frame
            tl[i] = stale ? std::numeric_limits<float>::quiet_NaN() : uni (rng);
            tr[i] = stale ? std::numeric_limits<float>::quiet_NaN() : uni (rng);
        }
        // Runs of 1..12 bins over the band with moves of -6..6 (neighbours' outputs overlap).
        std::vector<gss::RegionRun> runs;
        for (int b = bandLo; b < bandLo + width;)
        {
            const int len = std::min (1 + static_cast<int> (uni (rng) * 12.0f), bandLo + width - b);
            runs.push_back ({ b, b + len, static_cast<int> (uni (rng) * 13.0f) - 6 });
            b += len;
        }
        std::vector<float> pL0 (static_cast<std::size_t> (numBins) + 8, 0.0f), pR0 (pL0), loud0 (pL0);
        std::vector<std::uint32_t> win0 (pL0.size(), 0);
        for (std::size_t i = 0; i < static_cast<std::size_t> (numBins); ++i)
        {
            pL0[i] = uni (rng);
            pR0[i] = uni (rng);
            loud0[i] = 0.6f * uni (rng);
            win0[i] = 0x10000u * (1 + static_cast<std::uint32_t> (uni (rng) * 50.0f));
        }
        auto pL = pL0, pR = pR0, loud = loud0, pLs = pL0, pRs = pR0, louds = loud0;
        auto win = win0, wins = win0;
        const std::uint32_t record = 1234;
        const int numRuns = static_cast<int> (runs.size());
        gss::accumulateRuns (runs.data(), numRuns, tl.data(), tr.data(), bandLo, record, pL.data(), pR.data(), loud.data(), win.data());
        gss::accumulateRunsScalar (runs.data(), numRuns, tl.data(), tr.data(), bandLo, record, pLs.data(), pRs.data(), louds.data(), wins.data());
        CHECK (std::memcmp (pL.data(), pLs.data(), pL.size() * sizeof (float)) == 0);
        CHECK (std::memcmp (pR.data(), pRs.data(), pR.size() * sizeof (float)) == 0);
        CHECK (std::memcmp (loud.data(), louds.data(), loud.size() * sizeof (float)) == 0);
        CHECK (win == wins);

        // Per-bin reference: even runs, then odd runs, strict "louder than" for the winner.
        std::vector<double> refL (pL0.begin(), pL0.end()), refR (pR0.begin(), pR0.end());
        std::vector<float> refLoud = loud0;
        std::vector<std::uint32_t> refWin = win0;
        for (int pass = 0; pass < 2; ++pass)
            for (int r = pass; r < numRuns; r += 2)
                for (int b = runs[static_cast<std::size_t> (r)].lo; b < runs[static_cast<std::size_t> (r)].hi; ++b)
                {
                    const auto o = static_cast<std::size_t> (b + runs[static_cast<std::size_t> (r)].delta);
                    const float vl = tl[static_cast<std::size_t> (b - bandLo)], vr = tr[static_cast<std::size_t> (b - bandLo)];
                    refL[o] += vl;
                    refR[o] += vr;
                    if (vl + vr > refLoud[o])
                    {
                        refLoud[o] = vl + vr;
                        refWin[o] = (record << 16) | static_cast<std::uint16_t> (runs[static_cast<std::size_t> (r)].delta);
                    }
                }
        double worst = 0.0;
        for (std::size_t i = 0; i < pL.size(); ++i)
            worst = std::fmax (worst, std::fmax (std::abs (pL[i] - refL[i]), std::abs (pR[i] - refR[i])));
        CHECK (worst < 1e-5);
        CHECK (win == refWin);
        // Static runs carry the static mark instead of their delta.
        auto winMarked = win0, winMarkedScalar = win0;
        auto pLm = pL0, pRm = pR0, loudm = loud0, pLms = pL0, pRms = pR0, loudms = loud0;
        gss::accumulateRuns (runs.data(), numRuns, tl.data(), tr.data(), bandLo, record, pLm.data(), pRm.data(), loudm.data(), winMarked.data(), true);
        gss::accumulateRunsScalar (runs.data(), numRuns, tl.data(), tr.data(), bandLo, record, pLms.data(), pRms.data(), loudms.data(), winMarkedScalar.data(), true);
        CHECK (winMarked == winMarkedScalar && pLm == pL);
        bool marked = true;
        for (std::size_t i = 0; i < win.size(); ++i)
            marked = marked && (win[i] == win0[i] ? winMarked[i] == win0[i] : winMarked[i] == ((record << 16) | gss::staticPayloadMark));
        CHECK (marked);
        for (std::size_t i = static_cast<std::size_t> (numBins); i < pL.size(); ++i)
            CHECK (pL[i] == 0.0f && pR[i] == 0.0f && loud[i] == 0.0f && win[i] == 0u);
    }
}

// A grain source's sample (float or half-precision ring).
float ringSample (const gss::GrainSource& g, int channel, std::int64_t q)
{
    const auto i = static_cast<std::size_t> (q) & g.mask;
    return g.ring16[channel] != nullptr ? gss::dsp::halfToFloat (g.ring16[channel][i]) : g.ring[channel][i];
}

std::vector<float> sine (double hz, int sr, int samples, float amplitude, double phase = 0.0)
{
    std::vector<float> x (static_cast<std::size_t> (samples));
    for (int i = 0; i < samples; ++i)
        x[static_cast<std::size_t> (i)] = amplitude * static_cast<float> (std::sin (6.283185307179586 * hz * i / sr + phase));
    return x;
}

std::vector<float> mix (const std::vector<float>& a, const std::vector<float>& b)
{
    std::vector<float> out (a.size());
    for (std::size_t i = 0; i < a.size(); ++i)
        out[i] = a[i] + b[i];
    return out;
}

// The engine tests keep the whole input in the spectral store and use the quick stand-in
// layers (the transient split and the real NMF have tests of their own).
gss::AssetBuildOptions engineOptions (int layers = 6)
{
    gss::AssetBuildOptions options;
    options.numLayers = layers;
    options.splitTransients = false;
    options.realNmf = false;
    return options;
}

gss::SlotAsset stereoAsset (const std::vector<float>& left, const std::vector<float>& right, int sr)
{
    const float* channels[2] = { left.data(), right.data() };
    return gss::buildSlotAsset (channels, 2, static_cast<int> (left.size()), sr, gss::Key { 9, gss::Mode::major }, engineOptions());
}

// An A-major arpeggio, 20 cents sharp (so snapping moves it), with different left / right
// mixes and a quiet drone: the region tables change from frame to frame.
void arpeggioSignal (int sr, double seconds, std::vector<float>& left, std::vector<float>& right)
{
    const double notes[] { 440.0, 554.37, 659.26, 739.99, 880.0 };
    const double sharp = std::pow (2.0, 0.2 / 12.0);
    const int samples = static_cast<int> (seconds * sr), noteLength = sr * 3 / 10;
    left.assign (static_cast<std::size_t> (samples), 0.0f);
    right.assign (left.size(), 0.0f);
    double phase = 0.0;
    for (int i = 0; i < samples; ++i)
    {
        const double hz = notes[(i / noteLength) % 5] * sharp;
        phase += 6.283185307179586 * hz / sr;
        const double env = 0.5 - 0.5 * std::cos (6.283185307179586 * (i % noteLength) / noteLength);
        const double drone = 0.05 * std::sin (6.283185307179586 * 110.0 * sharp * i / sr);
        left[static_cast<std::size_t> (i)] = static_cast<float> (0.25 * env * std::sin (phase) + drone);
        right[static_cast<std::size_t> (i)] = static_cast<float> (0.12 * env * std::sin (phase + 0.7) + 1.5 * drone);
    }
}

gss::SlotAsset arpeggioAsset (int sr, double seconds)
{
    std::vector<float> left, right;
    arpeggioSignal (sr, seconds, left, right);
    return stereoAsset (left, right, sr);
}

// Frequency of the strongest component of the last 32768 samples (Hann, parabolic peak).
double dominantHz (const std::vector<float>& x, int sr)
{
    const int n = 32768;
    gss::dsp::RealFft fft (n);
    std::vector<float> frame (static_cast<std::size_t> (n));
    const std::size_t offset = x.size() - static_cast<std::size_t> (n);
    for (int i = 0; i < n; ++i)
        frame[static_cast<std::size_t> (i)] = x[offset + static_cast<std::size_t> (i)]
                                            * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * i / n));
    std::vector<std::complex<float>> spec (static_cast<std::size_t> (fft.numBins()));
    fft.forward (frame.data(), spec.data());
    int k = 10;
    for (int b = 10; b < n / 2 - 1; ++b)
        if (std::abs (spec[static_cast<std::size_t> (b)]) > std::abs (spec[static_cast<std::size_t> (k)]))
            k = b;
    const double l = std::log (std::abs (spec[static_cast<std::size_t> (k) - 1]) + 1e-20);
    const double c = std::log (std::abs (spec[static_cast<std::size_t> (k)]) + 1e-20);
    const double r = std::log (std::abs (spec[static_cast<std::size_t> (k) + 1]) + 1e-20);
    const double shift = 0.5 * (l - r) / (l - 2.0 * c + r);
    return (k + shift) * sr / n;
}

void testAsset()
{
    const int sr = 44100;
    // Left and right differ in level and phase, so a mixed-up channel plane shows.
    const auto left = sine (452.0, sr, 4 * sr, 0.3f), right = sine (452.0, sr, 4 * sr, 0.1f, 1.1);
    const gss::SlotAsset asset = stereoAsset (left, right, sr);
    CHECK (asset.numBins == asset.fftSize / 2 + 1);
    CHECK (asset.magnitude.size() == asset.phase.size());

    // Region table invariants: every frame starts at bin 0 with strictly increasing regions.
    bool ordered = true;
    int maxCount = 0;
    for (int m = 0; m < asset.numFrames; ++m)
    {
        const std::uint32_t first = asset.regionStart[static_cast<std::size_t> (m)];
        const std::uint32_t last = asset.regionStart[static_cast<std::size_t> (m) + 1];
        ordered = ordered && last > first && asset.regionLo[first] == 0;
        for (std::uint32_t r = first + 1; r < last; ++r)
            ordered = ordered && asset.regionLo[r] > asset.regionLo[r - 1] && asset.regionLo[r] < asset.numBins;
        maxCount = std::max (maxCount, static_cast<int> (last - first));
    }
    CHECK (ordered);
    CHECK (maxCount == asset.maxRegionsPerFrame);

    // The region holding 452 Hz in a middle frame: measured within 0.5 Hz, snapped to A.
    const int m = asset.numFrames / 2;
    const int bin = static_cast<int> (std::lround (452.0 * asset.fftSize / sr));
    const std::uint32_t first = asset.regionStart[static_cast<std::size_t> (m)];
    const std::uint32_t last = asset.regionStart[static_cast<std::size_t> (m) + 1];
    std::uint32_t r = first;
    while (r + 1 < last && asset.regionLo[r + 1] <= bin)
        ++r;
    CHECK (std::abs (asset.regionHz[r] - 452.0f) < 0.5f);
    CHECK (asset.regionPc[r] == 9);
    const double expected = 69.0 - (69.0 + 12.0 * std::log2 (452.0 / 440.0));
    CHECK (std::abs (gss::dsp::halfToFloat (asset.regionCorrection[r]) - expected) < 0.01);

    // For each channel, magnitude x sum_k W H and the stored phase give back its own STFT.
    const int n = asset.fftSize;
    gss::dsp::RealFft fft (n);
    std::vector<float> frame (static_cast<std::size_t> (n));
    std::vector<std::complex<float>> spec (static_cast<std::size_t> (asset.numBins));
    for (int c = 0; c < 2; ++c)
    {
        const auto& x = c == 0 ? left : right;
        for (int i = 0; i < n; ++i)
        {
            const int s = m * asset.hop - n / 2 + i;
            frame[static_cast<std::size_t> (i)] = x[static_cast<std::size_t> (s)] * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * i / n));
        }
        fft.forward (frame.data(), spec.data());
        double worstMag = 0.0, worstPhase = 0.0;
        for (int b = bin - 6; b <= bin + 6; ++b)
        {
            double total = 0.0;
            for (int j = 0; j < asset.numLayers; ++j)
                total += static_cast<double> (asset.W[static_cast<std::size_t> (b * asset.numLayers + j)])
                       * asset.H[static_cast<std::size_t> (j * asset.numFrames + m)];
            const double mag = gss::dsp::halfToFloat (asset.magnitudeFrame (c, m)[b]) * total;
            const double exact = std::abs (spec[static_cast<std::size_t> (b)]);
            worstMag = std::fmax (worstMag, std::abs (mag - exact) / exact);
            const double ph = asset.phaseFrame (c, m)[b] * (6.283185307179586 / 65536.0);
            worstPhase = std::fmax (worstPhase, std::abs (std::arg (std::polar (1.0, ph) * std::conj (std::complex<double> (spec[static_cast<std::size_t> (b)])))));
        }
        CHECK (worstMag < 2e-3);
        CHECK (worstPhase < 2e-4);
    }

    bool threw = false;
    try { stereoAsset (std::vector<float> (100), std::vector<float> (100), sr); }
    catch (const std::exception&) { threw = true; }
    CHECK (! threw);
    const float* one[1] = { left.data() };
    gss::AssetBuildOptions tooBig;
    tooBig.fftSize = 65536;
    threw = false;
    try { gss::buildSlotAsset (one, 1, 1000, sr, gss::Key {}, tooBig); }
    catch (const std::exception&) { threw = true; }
    CHECK (threw);
}

struct Render
{
    std::vector<float> left, right;
};

Render render (const gss::SlotAsset& asset, const gss::TileSettings& s, int frames, std::uint64_t seed = 2024)
{
    gss::TileEngine engine;
    engine.prepare (asset, 6);
    engine.start (s, seed);
    Render out { std::vector<float> (static_cast<std::size_t> (frames * asset.hop)), {} };
    out.right.resize (out.left.size());
    for (int f = 0; f < frames; ++f)
        engine.renderFrame (out.left.data() + f * asset.hop, out.right.data() + f * asset.hop);
    return out;
}

double rmsDb (const std::vector<float>& x, std::size_t from)
{
    double sum = 0.0;
    for (std::size_t i = from; i < x.size(); ++i)
        sum += static_cast<double> (x[i]) * x[i];
    return 10.0 * std::log10 (sum / static_cast<double> (x.size() - from) + 1e-30);
}

gss::TileSettings tileSettings (float shape, int steps, float strength)
{
    gss::TileSettings s;
    s.shape = shape;
    s.startSec = 1.0;
    s.spraySec = 0.05;
    s.steps = steps;
    s.snapStrength = strength;
    return s;
}

// A sine through the whole engine comes out at the in-key target pitch.
void testTileEnginePitch()
{
    const int sr = 44100;
    const auto a4 = sine (440.0, sr, 4 * sr, 0.3f);
    const gss::SlotAsset inTune = stereoAsset (a4, a4, sr);
    const double same = dominantHz (render (inTune, tileSettings (1.0f, 0, 1.0f), 40).left, sr);
    const double up2 = dominantHz (render (inTune, tileSettings (1.0f, 2, 1.0f), 40).left, sr);     // A -> C#
    const double down1 = dominantHz (render (inTune, tileSettings (1.0f, -1, 1.0f), 40).left, sr);  // A -> G#
    std::printf ("  engine pitch: 440 -> %.2f (0), %.2f (+2), %.2f (-1)\n", same, up2, down1);
    CHECK (std::abs (same - 440.0) < 1.0);
    CHECK (std::abs (up2 - 554.365) < 1.5);
    CHECK (std::abs (down1 - 415.305) < 1.0);

    const auto sharpSine = sine (452.0, sr, 4 * sr, 0.3f);
    const gss::SlotAsset sharp = stereoAsset (sharpSine, sharpSine, sr);
    const double snapped = dominantHz (render (sharp, tileSettings (1.0f, 0, 1.0f), 40).left, sr);
    const double free = dominantHz (render (sharp, tileSettings (1.0f, 0, 0.0f), 40).left, sr);
    const double half = dominantHz (render (sharp, tileSettings (1.0f, 0, 0.5f), 40).left, sr);
    std::printf ("  engine snap: 452 -> %.2f (strength 1), %.2f (0), %.2f (0.5)\n", snapped, free, half);
    CHECK (std::abs (snapped - 440.0) < 1.0);
    CHECK (std::abs (free - 452.0) < 1.0);
    CHECK (std::abs (half - 440.0 * std::sqrt (452.0 / 440.0)) < 1.0);

    // Two partials, louder A on the left and louder E on the right, at both ends of the tile
    // range: each channel keeps its own dominant note through the moves.
    const auto left = mix (sine (440.0, sr, 4 * sr, 0.3f), sine (659.255, sr, 4 * sr, 0.08f));
    const auto right = mix (sine (440.0, sr, 4 * sr, 0.08f), sine (659.255, sr, 4 * sr, 0.3f, 0.4));
    const gss::SlotAsset pair = stereoAsset (left, right, sr);
    for (float shape : { 0.6f, 1.0f })
    {
        const Render still = render (pair, tileSettings (shape, 0, 1.0f), 40);
        const Render up = render (pair, tileSettings (shape, 2, 1.0f), 40);  // A -> C#, E -> G#
        const double l0 = dominantHz (still.left, sr), r0 = dominantHz (still.right, sr);
        const double l2 = dominantHz (up.left, sr), r2 = dominantHz (up.right, sr);
        std::printf ("  stereo, shape %.1f: L %.2f -> %.2f, R %.2f -> %.2f\n", shape, l0, l2, r0, r2);
        CHECK (std::abs (l0 - 440.0) < 1.5 && std::abs (r0 - 659.255) < 1.5);
        CHECK (std::abs (l2 - 554.365) < 1.5 && std::abs (r2 - 830.609) < 1.5);
    }
}

// The region-move cache changes nothing: an engine with it and one without give bit-identical
// output and frame powers through restarts with other steps, snap strength changes between
// and during notes, a fast playhead, and a spray wide enough for source frames to share slots.
void testTileEngineCache()
{
    const int sr = 44100;
    const gss::SlotAsset asset = arpeggioAsset (sr, 16.0);
    gss::TileEngine cached, direct;
    cached.prepare (asset, 6);
    direct.prepare (asset, 6);
    direct.setRegionCacheEnabled (false);
    std::vector<float> l1 (static_cast<std::size_t> (asset.hop)), r1 (l1.size()), l2 (l1.size()), r2 (l1.size());
    int frame = 0, mismatches = 0;
    auto run = [&] (int frames, bool modulate) {
        for (int f = 0; f < frames; ++f, ++frame)
        {
            if (modulate)
            {
                const float strength = 0.35f + 0.3f * std::sin (0.4f * static_cast<float> (frame));
                cached.setSnapStrength (strength);
                direct.setSnapStrength (strength);
            }
            std::fill (l1.begin(), l1.end(), 0.0f);
            std::fill (r1.begin(), r1.end(), 0.0f);
            std::fill (l2.begin(), l2.end(), 0.0f);
            std::fill (r2.begin(), r2.end(), 0.0f);
            cached.renderFrame (l1.data(), r1.data());
            direct.renderFrame (l2.data(), r2.data());
            const std::size_t bytes = l1.size() * sizeof (float);
            const std::size_t powerBytes = static_cast<std::size_t> (asset.numBins) * sizeof (float);
            mismatches += std::memcmp (l1.data(), l2.data(), bytes) != 0 || std::memcmp (r1.data(), r2.data(), bytes) != 0
                       || std::memcmp (cached.framePower (0), direct.framePower (0), powerBytes) != 0
                       || std::memcmp (cached.framePower (1), direct.framePower (1), powerBytes) != 0;
        }
    };
    gss::TileSettings s = tileSettings (1.0f, 0, 1.0f);
    s.startSec = 0.5;
    s.spraySec = 0.4;
    cached.start (s, 11);
    direct.start (s, 11);
    run (25, false);
    cached.setSnapStrength (0.35f);  // between notes
    direct.setSnapStrength (0.35f);
    run (15, false);
    s.steps = 2;  // new note at the same place with other steps: cached moves must not survive
    s.snapStrength = 0.35f;
    cached.start (s, 11);
    direct.start (s, 11);
    run (15, false);
    s = tileSettings (0.6f, 2, 0.35f);
    s.speed = 2.0;
    cached.start (s, 12);
    direct.start (s, 12);
    run (20, true);
    s = tileSettings (1.0f, -3, 0.8f);
    s.startSec = 8.0;
    s.spraySec = 7.5;  // source frames more than 256 apart share cache slots
    cached.start (s, 13);
    direct.start (s, 13);
    run (25, false);
    CHECK (mismatches == 0);
}

// Frequency-domain left-right phase difference at the strongest bin of the last 32768 samples.
double stereoPhase (const std::vector<float>& left, const std::vector<float>& right)
{
    const int n = 32768;
    gss::dsp::RealFft fft (n);
    std::vector<float> frame (static_cast<std::size_t> (n));
    std::vector<std::complex<float>> l (static_cast<std::size_t> (fft.numBins())), r (l.size());
    for (int c = 0; c < 2; ++c)
    {
        const auto& x = c == 0 ? left : right;
        const std::size_t offset = x.size() - static_cast<std::size_t> (n);
        for (int i = 0; i < n; ++i)
            frame[static_cast<std::size_t> (i)] = x[offset + static_cast<std::size_t> (i)]
                                                * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * i / n));
        fft.forward (frame.data(), c == 0 ? l.data() : r.data());
    }
    std::size_t k = 10;
    for (std::size_t b = 10; b < l.size(); ++b)
        if (std::abs (l[b]) > std::abs (l[k]))
            k = b;
    return std::arg (std::complex<double> (l[k]) * std::conj (std::complex<double> (r[k])));
}

// With one layer every share is exactly one, so a steady sine keeps its frame power in every
// frame (no envelope pumping, nothing lost or doubled when regions move), and the output keeps
// the source's left-right phase difference (linked stereo).
void testTileEngineEnergy()
{
    const int sr = 44100;
    const auto left = sine (440.0, sr, 4 * sr, 0.3f), right = sine (440.0, sr, 4 * sr, 0.2f, 1.1);
    const float* channels[2] = { left.data(), right.data() };
    const gss::SlotAsset asset = gss::buildSlotAsset (channels, 2, static_cast<int> (left.size()), sr, gss::Key { 9, gss::Mode::major }, engineOptions (1));
    const int m = asset.numFrames / 2;
    double source = 0.0;
    for (int c = 0; c < 2; ++c)
        for (int b = 0; b < asset.numBins; ++b)
        {
            const double x = gss::dsp::halfToFloat (asset.magnitudeFrame (c, m)[b]) * asset.W[static_cast<std::size_t> (b)]
                           * asset.H[static_cast<std::size_t> (m)];
            source += x * x;
        }
    const double sourcePhase = stereoPhase (left, right);
    for (float shape : { 0.6f, 1.0f })
        for (int steps : { 0, 2 })
        {
            gss::TileEngine engine;
            engine.prepare (asset, 6);
            engine.start (tileSettings (shape, steps, 0.0f), 77);
            const int frames = 40;
            std::vector<float> l (static_cast<std::size_t> (frames * asset.hop)), r (l.size());
            double worst = 0.0;
            for (int f = 0; f < frames; ++f)
            {
                engine.renderFrame (l.data() + f * asset.hop, r.data() + f * asset.hop);
                double power = 0.0;
                for (int b = 0; b < asset.numBins; ++b)
                    power += static_cast<double> (engine.framePower (0)[b]) + engine.framePower (1)[b];
                if (f >= 12)
                    worst = std::fmax (worst, std::abs (power / source - 1.0));
            }
            const double phaseError = std::abs (std::arg (std::polar (1.0, stereoPhase (l, r) - sourcePhase)));
            std::printf ("  one layer, shape %.1f, steps %d: frame power within %.2f %%, stereo phase off by %.3f rad\n",
                         shape, steps, 100.0 * worst, phaseError);
            CHECK (worst < 0.02);
            CHECK (phaseError < 0.1);
        }
}

// The level hardly depends on the steps or the snap strength (energy is kept when moved
// regions overlap), and rendering before start() with few layers is safe.
void testTileEngineLevel()
{
    const int sr = 44100;
    const gss::SlotAsset asset = arpeggioAsset (sr, 8.0);
    const std::size_t skip = static_cast<std::size_t> (15 * asset.hop);
    const double reference = rmsDb (render (asset, tileSettings (1.0f, 0, 1.0f), 80).left, skip);
    double worst = 0.0;
    for (const auto& [steps, strength] : { std::pair { 2, 1.0f }, std::pair { -3, 1.0f }, std::pair { 0, 0.0f }, std::pair { 4, 0.5f } })
        worst = std::fmax (worst, std::abs (rmsDb (render (asset, tileSettings (1.0f, steps, strength), 80).left, skip) - reference));
    std::printf ("  level spread over steps and snap strength: %.2f dB\n", worst);
    CHECK (worst < 1.0);

    gss::TileEngine fresh;
    fresh.prepare (asset, 2);
    std::vector<float> l (static_cast<std::size_t> (asset.hop)), r (l.size());
    for (int f = 0; f < 10; ++f)
        fresh.renderFrame (l.data(), r.data());
    CHECK (std::isfinite (rmsDb (l, 0)));
}
void testUnitFromPhase()
{
    double worst = 0.0;
    for (std::uint32_t p = 0; p < 65536; ++p)
    {
        float c, s;
        gss::dsp::unitFromPhase (p, c, s);
        const double angle = 6.283185307179586 * p / 65536.0;
        worst = std::fmax (worst, std::fmax (std::abs (c - std::cos (angle)), std::abs (s - std::sin (angle))));
    }
    CHECK (worst < 4e-7);
    float c, s;
    gss::dsp::unitFromPhase (0x12345u << 16 | 0x8000u, c, s);  // only the low 16 bits count
    CHECK (std::abs (c + 1.0f) < 1e-6f && std::abs (s) < 1e-6f);
#if GSS_HAVE_AVX2
    double worst8 = 0.0;
    for (std::uint32_t p = 0; p < 65536; p += 8)
    {
        alignas (32) std::int32_t in[8];
        alignas (32) float co[8], si[8];
        for (int k = 0; k < 8; ++k)
            in[k] = static_cast<std::int32_t> (p + static_cast<std::uint32_t> (k));
        __m256 vc, vs;
        gss::dsp::unitFromPhase (_mm256_load_si256 (reinterpret_cast<const __m256i*> (in)), vc, vs);
        _mm256_store_ps (co, vc);
        _mm256_store_ps (si, vs);
        for (int k = 0; k < 8; ++k)
        {
            const double angle = 6.283185307179586 * in[k] / 65536.0;
            worst8 = std::fmax (worst8, std::fmax (std::abs (co[k] - std::cos (angle)), std::abs (si[k] - std::sin (angle))));
        }
    }
    CHECK (worst8 < 4e-7);
#endif
}

// Pitched share and frame-to-frame peak matches in the asset.
void testAssetPitchedShare()
{
    const int sr = 44100;
    const auto x = sine (452.0, sr, 3 * sr, 0.3f);
    const gss::SlotAsset tone = stereoAsset (x, x, sr);
    const int m = tone.numFrames / 2;
    const int bin = static_cast<int> (std::lround (452.0 * tone.fftSize / sr));
    CHECK (tone.pitchedShareFrame (m)[bin] >= 250);
    // The region holding the tone continues the one holding it in the previous frame.
    auto regionAt = [&tone] (int frame, int b) {
        std::uint32_t r = tone.regionStart[static_cast<std::size_t> (frame)];
        while (r + 1 < tone.regionStart[static_cast<std::size_t> (frame) + 1] && tone.regionLo[r + 1] <= b)
            ++r;
        return r;
    };
    const std::uint32_t here = regionAt (m, bin), before = regionAt (m - 1, bin);
    CHECK (tone.regionPrev[here] == static_cast<std::int16_t> (before - tone.regionStart[static_cast<std::size_t> (m) - 1]));
    CHECK (tone.regionPrev[tone.regionStart[0]] == -1);

    // White noise is mostly unpitched.
    std::vector<float> noiseLeft (static_cast<std::size_t> (2 * sr)), noiseRight (noiseLeft.size());
    std::mt19937 rng (3);
    std::normal_distribution<float> gauss (0.0f, 0.1f);
    for (std::size_t i = 0; i < noiseLeft.size(); ++i)
    {
        noiseLeft[i] = gauss (rng);
        noiseRight[i] = gauss (rng);
    }
    const gss::SlotAsset noise = stereoAsset (noiseLeft, noiseRight, sr);
    double sum = 0.0;
    for (std::uint8_t v : noise.pitchedShare)
        sum += v / 255.0;
    const double mean = sum / static_cast<double> (noise.pitchedShare.size());
    std::printf ("  pitched share: tone peak %d / 255, white noise mean %.3f\n", tone.pitchedShareFrame (m)[bin], mean);
    CHECK (mean < 0.25);
}

struct LayerRender
{
    std::vector<float> left, right;
    std::int64_t from = 0;  // source position of left[0]
};

// Sum of the given layers' streams over their complete range, rendering `frames` frames from
// `firstFrame`; `strengthAt` (if set) changes the snap strength before a given frame.
LayerRender renderLayers (const gss::SlotAsset& asset, const gss::LayerStreamSettings& settings, int firstFrame, int frames,
                          int numLayers, int strengthChangeFrame = -1, float newStrength = 0.0f)
{
    LayerRender out;
    for (int k = 0; k < numLayers; ++k)
    {
        gss::LayerStream stream;
        stream.prepare (asset, k, 1 << 18);
        stream.start (settings, firstFrame);
        for (int f = 0; f < frames; ++f)
        {
            if (f == strengthChangeFrame)
                stream.setSnapStrength (newStrength);
            const std::int64_t before = stream.readyEnd();
            stream.renderFrame();
            CHECK (stream.readyEnd() == before + asset.hop);
        }
        const std::int64_t from = stream.validFrom(), to = stream.readyEnd();
        if (k == 0)
        {
            out.from = from;
            out.left.assign (static_cast<std::size_t> (to - from), 0.0f);
            out.right.assign (out.left.size(), 0.0f);
        }
        std::vector<float> l (out.left.size()), r (l.size());
        stream.read (from, static_cast<int> (l.size()), l.data(), r.data());
        CHECK (l[5] == stream.sample (0, from + 5) && r[7] == stream.sample (1, from + 7));
        for (std::size_t i = 0; i < l.size(); ++i)
        {
            out.left[i] += l[i];
            out.right[i] += r[i];
        }
    }
    return out;
}

// Share of the energy within +-6 bins (+-8 Hz) of the strongest bin of the last 32768 samples.
double purity (const std::vector<float>& x)
{
    const int n = 32768;
    gss::dsp::RealFft fft (n);
    std::vector<float> frame (static_cast<std::size_t> (n));
    const std::size_t offset = x.size() - static_cast<std::size_t> (n);
    for (int i = 0; i < n; ++i)
        frame[static_cast<std::size_t> (i)] = x[offset + static_cast<std::size_t> (i)]
                                            * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * i / n));
    std::vector<std::complex<float>> spec (static_cast<std::size_t> (fft.numBins()));
    fft.forward (frame.data(), spec.data());
    std::size_t k = 0;
    double total = 0.0;
    for (std::size_t b = 0; b < spec.size(); ++b)
    {
        total += std::norm (spec[b]);
        if (std::norm (spec[b]) > std::norm (spec[k]))
            k = b;
    }
    double near = 0.0;
    for (std::size_t b = k - 6; b <= k + 6; ++b)
        near += std::norm (spec[b]);
    return near / total;
}

void testLayerStream()
{
    const int sr = 44100;
    // 1. Unmoved, the six layers' streams add back up to the source.
    {
        std::vector<float> left, right;
        arpeggioSignal (sr, 6.0, left, right);
        const gss::SlotAsset asset = stereoAsset (left, right, sr);
        gss::LayerStreamSettings s;
        s.steps = 0;
        s.snapStrength = 0.0f;
        const LayerRender out = renderLayers (asset, s, 20, 40, asset.numLayers);
        double signal = 0.0, error = 0.0;
        for (std::size_t i = 0; i < out.left.size(); ++i)
        {
            const auto at = static_cast<std::size_t> (out.from) + i;
            signal += static_cast<double> (left[at]) * left[at] + static_cast<double> (right[at]) * right[at];
            const double el = out.left[i] - left[at], er = out.right[i] - right[at];
            error += el * el + er * er;
        }
        const double snr = 10.0 * std::log10 (signal / (error + 1e-30));
        std::printf ("  layer streams, unmoved: sum of 6 layers vs source %.1f dB SNR over %zu samples\n", snr, out.left.size());
        CHECK (out.left.size() > static_cast<std::size_t> (30 * asset.hop));
        CHECK (snr > 50.0);
    }
    // 2. Moved and snapped: right pitch, clean, both channels.
    {
        const auto a4 = sine (440.0, sr, 4 * sr, 0.3f), a4r = sine (440.0, sr, 4 * sr, 0.2f, 1.1);
        const gss::SlotAsset tone = stereoAsset (a4, a4r, sr);
        const auto sharpSine = sine (452.0, sr, 4 * sr, 0.3f);
        const gss::SlotAsset sharp = stereoAsset (sharpSine, sharpSine, sr);
        struct Case { const gss::SlotAsset* asset; int steps; float strength; double expected; };
        const Case cases[] { { &tone, 2, 1.0f, 554.365 }, { &tone, -1, 1.0f, 415.305 }, { &tone, 0, 1.0f, 440.0 },
                             { &sharp, 0, 1.0f, 440.0 }, { &sharp, 0, 0.0f, 452.0 }, { &sharp, 0, 0.5f, 440.0 * std::sqrt (452.0 / 440.0) },
                             { &sharp, 3, 1.0f, 440.0 * std::exp2 (5.0 / 12.0) } };
        for (const Case& c : cases)
        {
            gss::LayerStreamSettings s;
            s.steps = c.steps;
            s.snapStrength = c.strength;
            const LayerRender out = renderLayers (*c.asset, s, 10, 50, c.asset->numLayers);
            const double hzL = dominantHz (out.left, sr), hzR = dominantHz (out.right, sr);
            const double clean = std::fmin (purity (out.left), purity (out.right));
            std::printf ("  layer streams, steps %+d strength %.1f: %.2f / %.2f Hz (expected %.2f), %.4f of the energy at the peak\n",
                         c.steps, c.strength, hzL, hzR, c.expected, clean);
            CHECK (std::abs (hzL - c.expected) < 0.5 && std::abs (hzR - c.expected) < 0.5);
            CHECK (clean > 0.99);
        }
        // A snap strength change mid-stream takes effect.
        gss::LayerStreamSettings s;
        s.snapStrength = 0.0f;
        const LayerRender out = renderLayers (sharp, s, 10, 60, sharp.numLayers, 20, 1.0f);
        CHECK (std::abs (dominantHz (out.left, sr) - 440.0) < 0.5);
    }
    // 3. Moving keeps the energy, and a glide (snap strength swept every frame, so moves change
    //    bin by bin and their parity flips the frame sign) stays smooth: a phase slip would click.
    {
        auto energyOf = [] (const LayerRender& r) {
            double e = 0.0;
            for (std::size_t i = 0; i < r.left.size(); ++i)
                e += static_cast<double> (r.left[i]) * r.left[i] + static_cast<double> (r.right[i]) * r.right[i];
            return e / static_cast<double> (r.left.size());
        };
        std::vector<float> left, right;
        arpeggioSignal (sr, 6.0, left, right);
        const gss::SlotAsset asset = stereoAsset (left, right, sr);
        gss::LayerStreamSettings unmoved, moved;
        unmoved.snapStrength = 0.0f;
        moved.steps = 2;
        const double ratioDb = 10.0 * std::log10 (energyOf (renderLayers (asset, moved, 20, 40, asset.numLayers))
                                                  / energyOf (renderLayers (asset, unmoved, 20, 40, asset.numLayers)));

        const auto sharpSine = sine (452.0, sr, 6 * sr, 0.3f);
        const gss::SlotAsset sharp = stereoAsset (sharpSine, sharpSine, sr);
        const int frames = 90;
        std::vector<float> glide;
        for (int k = 0; k < sharp.numLayers; ++k)
        {
            gss::LayerStream stream;
            stream.prepare (sharp, k, 1 << 18);
            gss::LayerStreamSettings s;
            s.snapStrength = 0.0f;
            stream.start (s, 10);
            for (int f = 0; f < frames; ++f)
            {
                stream.setSnapStrength (0.5f - 0.5f * std::cos (6.2831853f * static_cast<float> (f) / 30.0f));
                stream.renderFrame();
            }
            std::vector<float> l (static_cast<std::size_t> (stream.readyEnd() - stream.validFrom())), r (l.size());
            stream.read (stream.validFrom(), static_cast<int> (l.size()), l.data(), r.data());
            if (glide.empty())
                glide.assign (l.size(), 0.0f);
            for (std::size_t i = 0; i < l.size(); ++i)
                glide[i] += l[i];
        }
        const int n = 131072;
        gss::dsp::RealFft fft (n);
        std::vector<float> frame (static_cast<std::size_t> (n), 0.0f);
        const std::size_t length = std::min (glide.size(), static_cast<std::size_t> (n));
        for (std::size_t i = 0; i < length; ++i)
            frame[i] = glide[i] * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * static_cast<double> (i) / static_cast<double> (length)));
        std::vector<std::complex<float>> spec (static_cast<std::size_t> (fft.numBins()));
        fft.forward (frame.data(), spec.data());
        double low = 0.0, high = 0.0;
        for (std::size_t b = 0; b < spec.size(); ++b)
            (static_cast<double> (b) * sr / n > 1500.0 ? high : low) += std::norm (spec[b]);
        const double clicksDb = 10.0 * std::log10 (high / low + 1e-30);
        std::printf ("  layer streams: +2 steps keep the energy within %+.2f dB; a glide has %.1f dB above 1.5 kHz\n", ratioDb, clicksDb);
        CHECK (std::abs (ratioDb) < 0.5);
        CHECK (clicksDb < -60.0);
    }
    // 4. Without the static share, white noise mostly drops out and a tone stays.
    {
        std::vector<float> noiseLeft (static_cast<std::size_t> (3 * sr)), noiseRight (noiseLeft.size());
        std::mt19937 rng (4);
        std::normal_distribution<float> gauss (0.0f, 0.1f);
        for (std::size_t i = 0; i < noiseLeft.size(); ++i)
        {
            noiseLeft[i] = gauss (rng);
            noiseRight[i] = gauss (rng);
        }
        auto energy = [] (const LayerRender& r) {
            double e = 0.0;
            for (std::size_t i = 0; i < r.left.size(); ++i)
                e += static_cast<double> (r.left[i]) * r.left[i] + static_cast<double> (r.right[i]) * r.right[i];
            return e;
        };
        gss::LayerStreamSettings with, without;
        without.withStatic = false;
        const gss::SlotAsset noise = stereoAsset (noiseLeft, noiseRight, sr);
        const double noiseRatio = energy (renderLayers (noise, without, 10, 30, noise.numLayers)) / energy (renderLayers (noise, with, 10, 30, noise.numLayers));
        const auto x = sine (440.0, sr, 3 * sr, 0.3f);
        const gss::SlotAsset tone = stereoAsset (x, x, sr);
        const double toneRatio = energy (renderLayers (tone, without, 10, 30, tone.numLayers)) / energy (renderLayers (tone, with, 10, 30, tone.numLayers));
        std::printf ("  without the static share: noise keeps %.2f, a tone %.2f of its energy\n", noiseRatio, toneRatio);
        CHECK (noiseRatio < 0.4);
        CHECK (toneRatio > 0.9);
    }
}
// The eight-wide region rotations agree with the scalar ones and with a double-precision
// formula, for short and long frames, with and without history.
void testRegionRotations()
{
    std::mt19937 rng (21);
    std::uniform_real_distribution<float> uni (0.0f, 1.0f);
    const gss::Key a { 9, gss::Mode::major };
    const float invBinHz = 8192.0f / 44100.0f, turnsPerHz = 2048.0f / 44100.0f;
    int checked = 0;
    for (int count : { 0, 1, 7, 8, 13, 1000 })
        for (int steps : { 0, 2, -5 })
            for (float strength : { 0.0f, 0.4f, 1.0f })
                for (bool history : { false, true })
                {
                    const auto n = static_cast<std::size_t> (count) + 8;
                    std::vector<float> hz (n);
                    std::vector<std::int8_t> pc (n);
                    std::vector<gss::dsp::half> corr (n);
                    std::vector<std::int16_t> previous (n);
                    std::vector<std::uint32_t> before (n);
                    for (std::size_t i = 0; i < n; ++i)
                    {
                        hz[i] = 30.0f * std::pow (600.0f, uni (rng));
                        pc[i] = static_cast<std::int8_t> (static_cast<int> (uni (rng) * 13.0f) - 1);
                        corr[i] = gss::dsp::floatToHalf (pc[i] < 0 ? 0.0f : 3.0f * uni (rng) - 1.5f);
                        previous[i] = static_cast<std::int16_t> (static_cast<int> (uni (rng) * static_cast<float> (n)) - 1);
                        before[i] = static_cast<std::uint32_t> (rng());
                    }
                    float ratio[16];
                    int shift[12];
                    for (int p = 0; p < 12; ++p)
                    {
                        shift[p] = gss::diatonicShiftSemitones (p, steps, a);
                        ratio[p] = static_cast<float> (std::exp2 (shift[p] / 12.0));
                    }
                    for (int p = 12; p < 16; ++p)
                        ratio[p] = 1.0f;
                    std::vector<std::int32_t> d1 (n), d2 (n);
                    std::vector<std::uint32_t> t1 (n), t2 (n);
                    std::vector<float> c1 (n), s1 (n), c2 (n), s2 (n);
                    const std::uint32_t* prev = history ? before.data() : nullptr;
                    gss::computeRegionRotations (hz.data(), pc.data(), corr.data(), previous.data(), count, ratio, strength, invBinHz,
                                                 turnsPerHz, prev, d1.data(), t1.data(), c1.data(), s1.data());
                    gss::computeRegionRotationsScalar (hz.data(), pc.data(), corr.data(), previous.data(), count, ratio, strength,
                                                       invBinHz, turnsPerHz, prev, d2.data(), t2.data(), c2.data(), s2.data());
                    for (std::size_t i = 0; i < static_cast<std::size_t> (count); ++i)
                    {
                        ++checked;
                        if (pc[i] < 0)
                        {
                            CHECK (d1[i] == 0 && t1[i] == 0 && c1[i] == 1.0f && s1[i] == 0.0f);
                            CHECK (d2[i] == 0 && t2[i] == 0 && c2[i] == 1.0f && s2[i] == 0.0f);
                            continue;
                        }
                        const double semis = strength * static_cast<double> (gss::dsp::halfToFloat (corr[i])) + shift[pc[i]];
                        const double shiftHz = hz[i] * (std::exp2 (semis / 12.0) - 1.0);
                        const double bins = shiftHz * invBinHz;
                        const double turns = shiftHz * turnsPerHz;
                        const std::uint32_t base = history && previous[i] >= 0 ? before[static_cast<std::size_t> (previous[i])] : 0u;
                        const auto exactTheta = static_cast<std::uint32_t> (base + static_cast<std::uint32_t> (static_cast<std::int64_t> (
                                                    std::llround ((turns - std::floor (turns)) * 4294967296.0))));
                        const bool nearTie = std::abs (std::abs (bins) - std::floor (std::abs (bins)) - 0.5) < 1e-3;
                        for (int v = 0; v < 2; ++v)
                        {
                            const std::int32_t d = v == 0 ? d1[i] : d2[i];
                            const std::uint32_t t = v == 0 ? t1[i] : t2[i];
                            const float c = v == 0 ? c1[i] : c2[i], s = v == 0 ? s1[i] : s2[i];
                            const bool deltaOk = nearTie ? std::abs (d - bins) < 1.0 : d == static_cast<std::int32_t> (std::nearbyint (bins));
                            const bool thetaOk = std::abs (static_cast<std::int32_t> (t - exactTheta)) < (1 << 20);
                            const double angle = 6.283185307179586 * (t / 4294967296.0) + ((d & 1) != 0 ? 3.141592653589793 : 0.0);
                            const bool rotationOk = std::abs (c - std::cos (angle)) < 1e-4 && std::abs (s - std::sin (angle)) < 1e-4;
                            if (! (deltaOk && thetaOk && rotationOk))
                            {
                                std::printf ("rotation mismatch (%s): hz %g pc %d delta %d (%.3f) theta %u (%u)\n", v == 0 ? "fast" : "scalar",
                                             hz[i], pc[i], d, bins, t, exactTheta);
                                ++failures;
                            }
                        }
                    }
                }
    CHECK (checked > 10000);
}

// The four-bin-window region mover equals the scalar one bit for bit and a plain reference;
// lanes past a region's end (here NaN past the band) and the padding stay out of the result.
void testAddRotatedRegions()
{
    std::mt19937 rng (8);
    std::uniform_real_distribution<float> uni (-1.0f, 1.0f);
    const int nb = 200;
    for (int trial = 0; trial < 40; ++trial)
    {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        std::vector<std::complex<float>> inL (static_cast<std::size_t> (nb) + 4), inR (inL.size());
        for (std::size_t b = 0; b < inL.size(); ++b)
        {
            const bool padding = b >= static_cast<std::size_t> (nb);
            inL[b] = padding ? std::complex<float> (nan, nan) : std::complex<float> (uni (rng), uni (rng));
            inR[b] = padding ? std::complex<float> (nan, nan) : std::complex<float> (uni (rng), uni (rng));
        }
        // Regions over the whole frame, clipped as moveRegions does (lo + delta >= 0, hi + delta
        // <= nb), so the last windows reach into the NaN padding; one rotation each.
        std::vector<gss::RegionRun> regions;
        std::vector<float> rc, rs;
        for (int b = 0; b < nb;)
        {
            const int length = std::min (1 + static_cast<int> ((uni (rng) + 1.0f) * 5.5f), nb - b);
            const int d = static_cast<int> (uni (rng) * 6.9f);
            const int lo = std::max (b, -d), hi = std::min (b + length, nb - d);
            if (lo < hi)
            {
                const float angle = 3.14159265f * uni (rng);
                regions.push_back ({ lo, hi, d });
                rc.push_back (std::cos (angle));
                rs.push_back (std::sin (angle));
            }
            b += length;
        }
        std::vector<std::complex<float>> outL0 (inL.size()), outR0 (inL.size());
        for (std::size_t b = 0; b < static_cast<std::size_t> (nb); ++b)
        {
            outL0[b] = { uni (rng), uni (rng) };
            outR0[b] = { uni (rng), uni (rng) };
        }
        auto outL = outL0, outR = outR0, outLs = outL0, outRs = outR0;
        const int count = static_cast<int> (regions.size());
        gss::addRotatedRegions (regions.data(), rc.data(), rs.data(), count, inL.data(), inR.data(), outL.data(), outR.data());
        gss::addRotatedRegionsScalar (regions.data(), rc.data(), rs.data(), count, inL.data(), inR.data(), outLs.data(), outRs.data());
        double apart = 0.0;
        for (std::size_t b = 0; b < outL.size(); ++b)
            apart = std::fmax (apart, std::abs (outL[b] - outLs[b]) + std::abs (outR[b] - outRs[b]));
        CHECK (apart < 1e-6);
        std::vector<std::complex<double>> refL (outL0.begin(), outL0.end()), refR (outR0.begin(), outR0.end());
        for (std::size_t k = 0; k < regions.size(); ++k)
            for (int b = regions[k].lo; b < regions[k].hi; ++b)
            {
                const auto o = static_cast<std::size_t> (b + regions[k].delta), i = static_cast<std::size_t> (b);
                const std::complex<double> rot (rc[k], rs[k]);
                refL[o] += std::complex<double> (inL[i]) * rot;
                refR[o] += std::complex<double> (inR[i]) * rot;
            }
        double worst = 0.0;
        for (std::size_t b = 0; b < outL.size(); ++b)
            worst = std::fmax (worst, std::abs (std::complex<double> (outL[b]) - refL[b]) + std::abs (std::complex<double> (outR[b]) - refR[b]));
        CHECK (worst < 1e-5);
    }
}

// A harmonically rich tone (many regions per frame, so the eight-wide paths carry it): its
// fundamental lands on the target and a snap glide stays click-free.
void testLayerStreamRichTone()
{
    const int sr = 44100;
    const int samples = 5 * sr;
    std::vector<float> left (static_cast<std::size_t> (samples)), right (left.size());
    const double f0 = 110.0 * std::pow (2.0, 0.3 / 12.0);  // A2, 30 cents sharp
    for (int i = 0; i < samples; ++i)
    {
        double v = 0.0;
        for (int k = 1; k <= 30; ++k)
            v += std::sin (6.283185307179586 * f0 * k * i / sr + 0.37 * k) / k;
        left[static_cast<std::size_t> (i)] = static_cast<float> (0.15 * v);
        right[static_cast<std::size_t> (i)] = static_cast<float> (0.12 * v);
    }
    const gss::SlotAsset tone = stereoAsset (left, right, sr);
    const std::uint32_t mid = tone.regionStart[static_cast<std::size_t> (tone.numFrames / 2)];
    const int regions = static_cast<int> (tone.regionStart[static_cast<std::size_t> (tone.numFrames / 2) + 1] - mid);
    gss::LayerStreamSettings s;
    s.steps = 2;  // A -> C#
    const LayerRender up = renderLayers (tone, s, 10, 50, tone.numLayers);
    const double hz = dominantHz (up.left, sr);

    // Glide: snap strength swept every frame.
    std::vector<float> glide;
    for (int k = 0; k < tone.numLayers; ++k)
    {
        gss::LayerStream stream;
        stream.prepare (tone, k, 1 << 18);
        gss::LayerStreamSettings g;
        g.steps = 2;
        g.snapStrength = 0.0f;
        stream.start (g, 10);
        for (int f = 0; f < 80; ++f)
        {
            stream.setSnapStrength (0.5f - 0.5f * std::cos (6.2831853f * static_cast<float> (f) / 25.0f));
            stream.renderFrame();
        }
        std::vector<float> l (static_cast<std::size_t> (stream.readyEnd() - stream.validFrom())), r (l.size());
        stream.read (stream.validFrom(), static_cast<int> (l.size()), l.data(), r.data());
        if (glide.empty())
            glide.assign (l.size(), 0.0f);
        for (std::size_t i = 0; i < l.size(); ++i)
            glide[i] += l[i];
    }
    const int n = 131072;
    gss::dsp::RealFft fft (n);
    std::vector<float> frame (static_cast<std::size_t> (n), 0.0f);
    const std::size_t length = std::min (glide.size(), static_cast<std::size_t> (n));
    for (std::size_t i = 0; i < length; ++i)
        frame[i] = glide[i] * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * static_cast<double> (i) / static_cast<double> (length)));
    std::vector<std::complex<float>> spec (static_cast<std::size_t> (fft.numBins()));
    fft.forward (frame.data(), spec.data());
    double low = 0.0, high = 0.0;
    for (std::size_t b = 0; b < spec.size(); ++b)
        (static_cast<double> (b) * sr / n > 8000.0 ? high : low) += std::norm (spec[b]);
    const double clicksDb = 10.0 * std::log10 (high / low + 1e-30);
    std::printf ("  rich tone (%d regions per frame): fundamental %.2f Hz (C#3 138.59), glide %.1f dB above 8 kHz\n", regions, hz, clicksDb);

    // Two close partials of the same note (1000 and 1020 Hz, both B) move by the same number of
    // bins but at different rates: each keeps its own rotation, so each lands on its own target.
    {
        const auto pair = mix (sine (1000.0, sr, 4 * sr, 0.2f), sine (1020.0, sr, 4 * sr, 0.2f, 0.9));
        const gss::SlotAsset close = stereoAsset (pair, pair, sr);
        gss::LayerStreamSettings b;
        b.steps = 1;  // B -> C#, 2 semitones: both move 23 bins
        b.snapStrength = 0.0f;
        const LayerRender out = renderLayers (close, b, 10, 60, close.numLayers);
        const int fftSize = 65536;
        gss::dsp::RealFft longFft (fftSize);
        std::vector<float> x (static_cast<std::size_t> (fftSize));
        const std::size_t offset = out.left.size() - static_cast<std::size_t> (fftSize);
        for (int i = 0; i < fftSize; ++i)
            x[static_cast<std::size_t> (i)] = out.left[offset + static_cast<std::size_t> (i)]
                                            * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * i / fftSize));
        std::vector<std::complex<float>> spectrum (static_cast<std::size_t> (longFft.numBins()));
        longFft.forward (x.data(), spectrum.data());
        auto peakNear = [&] (double hzGuess) {
            const auto centre = static_cast<std::size_t> (std::lround (hzGuess * fftSize / sr));
            std::size_t k = centre - 8;
            for (std::size_t j = centre - 8; j <= centre + 8; ++j)
                if (std::abs (spectrum[j]) > std::abs (spectrum[k]))
                    k = j;
            const double l = std::log (std::abs (spectrum[k - 1])), c = std::log (std::abs (spectrum[k])), r = std::log (std::abs (spectrum[k + 1]));
            return (static_cast<double> (k) + 0.5 * (l - r) / (l - 2.0 * c + r)) * sr / fftSize;
        };
        const double ratio = std::exp2 (2.0 / 12.0);
        const double first = peakNear (1000.0 * ratio), second = peakNear (1020.0 * ratio);
        std::printf ("  close partials: %.2f / %.2f Hz (expected %.2f / %.2f)\n", first, second, 1000.0 * ratio, 1020.0 * ratio);
        CHECK (std::abs (first - 1000.0 * ratio) < 0.5 && std::abs (second - 1020.0 * ratio) < 0.5);
    }
    CHECK (regions >= 16);
    CHECK (std::abs (hz - 138.591) < 0.5);
    CHECK (clicksDb < -60.0);
}
void testMatchPeaks()
{
    const int previous[] { 10, 14, 30, 31, 50 };
    const int peaks[] { 12, 13, 16, 17, 29, 33, 34, 47, 53, 54, 70 };
    int out[11];
    gss::matchPeaks (previous, 5, peaks, 11, 3, out);
    // 12: 10 and 14 both 2 away -> the lower (10); 13 -> 14; 16 -> 14; 17 -> 14 (3 away);
    // 29 -> 30; 33 -> 31; 34 -> 31 (3 away); 47 -> 50; 53 -> 50; 54 -> none; 70 -> none.
    const int expected[] { 0, 1, 1, 1, 2, 3, 3, 4, 4, -1, -1 };
    for (int i = 0; i < 11; ++i)
        CHECK (out[i] == expected[i]);
    gss::matchPeaks (previous, 0, peaks, 11, 3, out);
    for (int v : out)
        CHECK (v == -1);
}

// The pitched share of a frame against a plain per-bin reference (sorted copies, mirrored
// edges); windows wider than the frame mirror more than once.
void testPitchedShareFrame()
{
    std::mt19937 rng (31);
    std::exponential_distribution<float> level (1.0f);
    auto reflect = [] (int i, int count) {
        while (i < 0 || i >= count)
            i = i < 0 ? -i - 1 : 2 * count - 1 - i;
        return i;
    };
    for (int numBins : { 7, 40, 300 })
        for (int timeFrames : { 1, 3, 5 })
            for (int freqBins : { 1, 9, 31 })
            {
                std::vector<std::vector<float>> frames (static_cast<std::size_t> (timeFrames), std::vector<float> (static_cast<std::size_t> (numBins)));
                std::vector<const float*> pointers;
                for (auto& f : frames)
                {
                    for (float& v : f)
                        v = level (rng) * (rng() % 5 == 0 ? 30.0f : 1.0f);  // some cells stand out
                    pointers.push_back (f.data());
                }
                std::vector<std::uint8_t> out (static_cast<std::size_t> (numBins));
                gss::computePitchedShareFrame (pointers.data(), timeFrames, numBins, freqBins, 3.0f, 12.0f, out.data());
                const auto& here = frames[static_cast<std::size_t> (timeFrames / 2)];
                for (int b = 0; b < numBins; ++b)
                {
                    std::vector<float> column, window;
                    for (const auto& f : frames)
                        column.push_back (f[static_cast<std::size_t> (b)]);
                    for (int i = b - freqBins / 2; i <= b + freqBins / 2; ++i)
                        window.push_back (here[static_cast<std::size_t> (reflect (i, numBins))]);
                    std::sort (column.begin(), column.end());
                    std::sort (window.begin(), window.end());
                    const double held = column[column.size() / 2], around = window[window.size() / 2];
                    const double db = 20.0 * std::log10 ((held + 1e-12) / (around + 1e-12));
                    const double expected = 255.0 * std::clamp ((db - 3.0) / 9.0, 0.0, 1.0);
                    if (std::abs (out[static_cast<std::size_t> (b)] - expected) > 0.51)
                    {
                        std::printf ("pitched share mismatch: bins %d frames %d window %d bin %d: %d vs %.2f\n", numBins, timeFrames,
                                     freqBins, b, out[static_cast<std::size_t> (b)], expected);
                        ++failures;
                    }
                }
            }
}

void testAssetRegionsAndValidation()
{
    const int sr = 44100;
    const auto x = mix (sine (220.0, sr, 3 * sr, 0.3f), sine (1000.0, sr, 3 * sr, 0.1f));
    const gss::SlotAsset asset = stereoAsset (x, x, sr);
    CHECK (gss::validateSlotAsset (asset).empty());
    // A frame with peaks: a stay-put region below the band, peak regions from kLo, one above.
    const gss::AssetBuildOptions options;
    const double binHz = static_cast<double> (sr) / asset.fftSize;
    const int kLo = static_cast<int> (std::ceil (options.fminHz / binHz));
    const int kHi = static_cast<int> (std::floor (options.fmaxFraction * sr / binHz));
    const int m = asset.numFrames / 2;
    const std::uint32_t first = asset.regionStart[static_cast<std::size_t> (m)], last = asset.regionStart[static_cast<std::size_t> (m) + 1];
    CHECK (last - first >= 4);
    CHECK (asset.regionLo[first] == 0 && asset.regionPc[first] == -1 && asset.regionLo[first + 1] == kLo);
    CHECK (asset.regionLo[last - 1] == kHi + 1 && asset.regionPc[last - 1] == -1);
    const std::uint8_t* share = asset.pitchedShareFrame (m);
    bool staticEdges = true;
    for (int b = 0; b < kLo; ++b)
        staticEdges = staticEdges && share[b] == 0;
    for (int b = kHi + 1; b < asset.numBins; ++b)
        staticEdges = staticEdges && share[b] == 0;
    CHECK (staticEdges);
    // Links point at the previous frame's matching region (the 220 Hz peak).
    const int bin = static_cast<int> (std::lround (220.0 / binHz));
    std::uint32_t here = first, before = asset.regionStart[static_cast<std::size_t> (m) - 1];
    while (asset.regionLo[here + 1] <= bin)
        ++here;
    while (asset.regionLo[before + 1] <= bin)
        ++before;
    CHECK (asset.regionPrev[here] == static_cast<std::int16_t> (before - asset.regionStart[static_cast<std::size_t> (m) - 1]));

    // Silence in the middle: frames without peaks, and the frame after them links nowhere.
    {
        auto gapped = mix (sine (330.0, sr, 3 * sr, 0.3f), sine (660.0, sr, 3 * sr, 0.05f));
        std::fill (gapped.begin() + sr, gapped.begin() + 2 * sr, 0.0f);
        const gss::SlotAsset withGap = stereoAsset (gapped, gapped, sr);
        CHECK (gss::validateSlotAsset (withGap).empty());
        int peakless = 0, linkedAfterGap = 0;
        for (int f = 1; f < withGap.numFrames; ++f)
        {
            const std::uint32_t a0 = withGap.regionStart[static_cast<std::size_t> (f) - 1], a1 = withGap.regionStart[static_cast<std::size_t> (f)];
            const std::uint32_t b1 = withGap.regionStart[static_cast<std::size_t> (f) + 1];
            if (a1 - a0 == 1)
            {
                ++peakless;
                for (std::uint32_t r = a1; r < b1; ++r)
                    linkedAfterGap += withGap.regionPrev[r] >= 0;
            }
        }
        CHECK (peakless > 5 && linkedAfterGap == 0);
    }

    // Corruptions are reported.
    auto broken = [&asset] (auto change) {
        gss::SlotAsset copy = asset;
        change (copy);
        return ! gss::validateSlotAsset (copy).empty();
    };
    CHECK (broken ([] (gss::SlotAsset& a) { a.regionPrev[a.regionStart[5] + 1] = 3000; }));
    CHECK (broken ([] (gss::SlotAsset& a) { a.regionPrev[1] = 0; }));  // frame 0 has no previous frame
    CHECK (broken ([] (gss::SlotAsset& a) { a.regionPc[7] = 12; }));
    CHECK (broken ([] (gss::SlotAsset& a) { a.regionLo[a.regionStart[3]] = 1; }));
    CHECK (broken ([] (gss::SlotAsset& a) { std::swap (a.regionLo[a.regionStart[4] + 1], a.regionLo[a.regionStart[4] + 2]); }));
    CHECK (broken ([] (gss::SlotAsset& a) { a.regionHz[9] = std::numeric_limits<float>::quiet_NaN(); }));
    CHECK (broken ([] (gss::SlotAsset& a) { a.magnitude.pop_back(); }));
    CHECK (broken ([] (gss::SlotAsset& a) { a.hop = 4096; }));
    CHECK (broken ([] (gss::SlotAsset& a) { a.maxRegionsPerFrame += 1; }));
    CHECK (broken ([] (gss::SlotAsset& a) { a.H[3] = -1.0f; }));
    // A pitched share inside an unsnapped region (the first region of each frame is one).
    CHECK (broken ([] (gss::SlotAsset& a) { a.pitchedShare[static_cast<std::size_t> (2 * a.numBins + 1)] = 9; }));
    CHECK (broken ([] (gss::SlotAsset& a) { a.pitchedShare[static_cast<std::size_t> (3 * a.numBins - 2)] = 9; }));  // last region

    // Hops that do not overlap-add to a constant are refused.
    const float* channels[1] = { x.data() };
    for (int hop : { 4096, 3072 })
    {
        gss::AssetBuildOptions bad;
        bad.hop = hop;
        bool threw = false;
        try { gss::buildSlotAsset (channels, 1, static_cast<int> (x.size()), sr, gss::Key {}, bad); }
        catch (const std::invalid_argument&) { threw = true; }
        CHECK (threw);
    }
}

// The ring: a stream with the smallest ring gives the same samples as one with a huge ring
// over many wraps; reading outside the valid range gives zeros; restarting a used stream
// equals a fresh one; streams may start before the source.
void testLayerStreamRing()
{
    const int sr = 44100;
    std::vector<float> left, right;
    arpeggioSignal (sr, 8.0, left, right);
    const gss::SlotAsset asset = stereoAsset (left, right, sr);
    gss::LayerStreamSettings s;
    s.steps = 2;
    gss::LayerStream small, large;
    small.prepare (asset, 1, 1);  // rounded up to 2 x fftSize
    large.prepare (asset, 1, 1 << 20);
    int mismatches = 0;
    auto compareTo = [&] (gss::LayerStream& a, gss::LayerStream& b, int frames) {
        std::vector<float> la (static_cast<std::size_t> (asset.hop)), ra (la.size()), lb (la.size()), rb (la.size());
        for (int f = 0; f < frames; ++f)
        {
            a.renderFrame();
            b.renderFrame();
            const std::int64_t from = a.readyEnd() - asset.hop;  // the hop this frame completed
            a.read (from, asset.hop, la.data(), ra.data());
            b.read (from, asset.hop, lb.data(), rb.data());
            mismatches += la != lb || ra != rb;
        }
    };
    small.start (s, -3);  // starts before the source
    large.start (s, -3);
    compareTo (small, large, 150);  // 150 x 2048 samples through a 16384-sample ring
    CHECK (mismatches == 0);

    // Reading across the edges of the valid range: zeros outside, the ring inside.
    const std::int64_t from = small.validFrom(), to = small.readyEnd();
    CHECK (to - from == (1 << 14));  // the ring keeps only finished samples (the sums in progress sit apart)
    std::vector<float> l (static_cast<std::size_t> (to - from + 200)), r (l.size()), l2 (static_cast<std::size_t> (to - from)), r2 (l2.size());
    small.read (from - 100, static_cast<int> (l.size()), l.data(), r.data());
    large.read (from, static_cast<int> (l2.size()), l2.data(), r2.data());
    bool zerosOutside = true, sameInside = true;
    for (std::size_t i = 0; i < l.size(); ++i)
    {
        const bool inside = i >= 100 && i < 100 + l2.size();
        if (inside)
            sameInside = sameInside && l[i] == l2[i - 100] && r[i] == r2[i - 100];
        else
            zerosOutside = zerosOutside && l[i] == 0.0f && r[i] == 0.0f;
    }
    CHECK (zerosOutside && sameInside);
    std::vector<float> one (8, 1.0f), two (8, 1.0f);
    small.read (to + 5, 8, one.data(), two.data());
    CHECK (one == std::vector<float> (8, 0.0f));
    small.read (from, 0, one.data(), two.data());  // nothing to do

    // A restarted stream equals a fresh one.
    gss::LayerStream fresh;
    fresh.prepare (asset, 1, 1);
    s.steps = -2;
    s.snapStrength = 0.6f;
    small.start (s, 40);
    fresh.start (s, 40);
    mismatches = 0;
    compareTo (small, fresh, 30);
    CHECK (mismatches == 0);
    CHECK (small.validFrom() >= small.readyEnd() - (1 << 14));

    bool threw = false;
    try { fresh.prepare (asset, asset.numLayers, 1); }
    catch (const std::invalid_argument&) { threw = true; }
    CHECK (threw);
}

// DC, rumble, sub-band tones and the top of the spectrum: outside the analysis band nothing
// moves and only the owner of the static parts renders it; DC and Nyquist bins reconstruct.
void testLayerStreamBandEdges()
{
    const int sr = 44100;
    const int samples = 4 * sr;
    auto energyIn = [sr] (const std::vector<float>& x, double loHz, double hiHz) {
        const int n = 65536;
        gss::dsp::RealFft fft (n);
        std::vector<float> frame (static_cast<std::size_t> (n));
        const std::size_t offset = x.size() - static_cast<std::size_t> (n);
        for (int i = 0; i < n; ++i)
            frame[static_cast<std::size_t> (i)] = x[offset + static_cast<std::size_t> (i)] * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * i / n));
        std::vector<std::complex<float>> spec (static_cast<std::size_t> (fft.numBins()));
        fft.forward (frame.data(), spec.data());
        double band = 0.0, total = 0.0;
        for (std::size_t b = 0; b < spec.size(); ++b)
        {
            const double hz = static_cast<double> (b) * sr / n;
            total += std::norm (spec[b]);
            if (hz >= loHz && hz < hiHz)
                band += std::norm (spec[b]);
        }
        return 10.0 * std::log10 (band / total + 1e-30);
    };
    // A tone with DC offset and 12 Hz rumble, moved up: nothing new appears at 25..60 Hz and
    // the low end keeps its level.
    std::vector<float> x (static_cast<std::size_t> (samples));
    for (int i = 0; i < samples; ++i)
        x[static_cast<std::size_t> (i)] = static_cast<float> (0.3 * std::sin (6.283185307179586 * 220.0 * i / sr) + 0.2
                                                             + 0.1 * std::sin (6.283185307179586 * 12.0 * i / sr));
    const gss::SlotAsset rumble = stereoAsset (x, x, sr);
    gss::LayerStreamSettings up;
    up.steps = 2;
    const LayerRender moved = renderLayers (rumble, up, 10, 60, rumble.numLayers);
    const double gap = energyIn (moved.left, 25.0, 60.0), low = energyIn (moved.left, 0.0, 25.0), sourceLow = energyIn (x, 0.0, 25.0);
    std::printf ("  band edges: moved tone with DC and rumble: 25-60 Hz %.1f dB, below 25 Hz %.1f dB (source %.1f dB)\n", gap, low, sourceLow);
    CHECK (gap < -60.0);
    CHECK (std::abs (low - sourceLow) < 1.0);

    // A 20 Hz tone (below the band) belongs to the static parts: a voice without them is silent.
    const auto sub = sine (20.0, sr, samples, 0.3f);
    const gss::SlotAsset subAsset = stereoAsset (sub, sub, sr);
    gss::LayerStreamSettings owner, other;
    owner.steps = other.steps = 3;
    other.withStatic = false;
    auto energy = [] (const LayerRender& r) {
        double e = 0.0;
        for (float v : r.left)
            e += static_cast<double> (v) * v;
        return e;
    };
    const double ratio = energy (renderLayers (subAsset, other, 10, 30, subAsset.numLayers))
                       / energy (renderLayers (subAsset, owner, 10, 30, subAsset.numLayers));
    std::printf ("  band edges: a 20 Hz tone in a voice without the static parts keeps %.4f of its energy\n", ratio);
    CHECK (ratio < 1e-3);

    // Unmoved, noise with DC and a tone near Nyquist reconstructs (the DC / Nyquist bins).
    std::vector<float> nl (static_cast<std::size_t> (samples)), nr (nl.size());
    std::mt19937 rng (12);
    std::normal_distribution<float> gauss (0.0f, 0.05f);
    for (int i = 0; i < samples; ++i)
    {
        const float top = 0.1f * static_cast<float> (std::cos (3.141592653589793 * i * 0.9995));
        nl[static_cast<std::size_t> (i)] = gauss (rng) + 0.15f + top;
        nr[static_cast<std::size_t> (i)] = gauss (rng) - 0.1f + top;
    }
    const gss::SlotAsset edges = stereoAsset (nl, nr, sr);
    gss::LayerStreamSettings still;
    still.snapStrength = 0.0f;
    const LayerRender out = renderLayers (edges, still, 20, 30, edges.numLayers);
    double signal = 0.0, error = 0.0;
    for (std::size_t i = 0; i < out.left.size(); ++i)
    {
        const auto at = static_cast<std::size_t> (out.from) + i;
        signal += static_cast<double> (nl[at]) * nl[at] + static_cast<double> (nr[at]) * nr[at];
        error += std::pow (out.left[i] - nl[at], 2.0) + std::pow (out.right[i] - nr[at], 2.0);
    }
    const double snr = 10.0 * std::log10 (signal / error);
    std::printf ("  band edges: noise + DC + near-Nyquist tone, unmoved: %.1f dB SNR\n", snr);
    CHECK (snr > 60.0);
}

// P2 in the tile engine: only the pitched share moves. A tone over band-limited noise, moved up
// two steps: the tone lands on its target, the noise stays where it was (the old behaviour moved
// it up with the regions); a voice without the static share drops the noise but keeps the tone.
void testTileEngineStatic()
{
    const int sr = 44100, samples = 4 * sr;
    // Noise through two band-pass biquads around 2.2 kHz (Q 5), plus a 440 Hz tone.
    std::vector<float> noise (static_cast<std::size_t> (samples));
    std::mt19937 rng (17);
    std::normal_distribution<float> gauss (0.0f, 1.0f);
    const double w0 = 6.283185307179586 * 2200.0 / sr, alpha = std::sin (w0) / (2.0 * 5.0);
    const double b0 = alpha, b2 = -alpha, a0 = 1.0 + alpha, a1 = -2.0 * std::cos (w0), a2 = 1.0 - alpha;
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0, u1 = 0, u2 = 0, v1 = 0, v2 = 0;
    for (std::size_t i = 0; i < noise.size(); ++i)
    {
        const double x = gauss (rng);
        const double y = (b0 * x + b2 * x2 - a1 * y1 - a2 * y2) / a0;
        x2 = x1; x1 = x; y2 = y1; y1 = y;
        const double v = (b0 * y + b2 * u2 - a1 * v1 - a2 * v2) / a0;
        u2 = u1; u1 = y; v2 = v1; v1 = v;
        noise[i] = static_cast<float> (0.4 * v);
    }
    const auto x = mix (noise, sine (440.0, sr, samples, 0.2f));
    std::vector<float> quieter (noise.size());
    for (std::size_t i = 0; i < noise.size(); ++i)
        quieter[i] = 0.5f * noise[i];
    const auto y = mix (quieter, sine (440.0, sr, samples, 0.25f, 0.3));  // right: noise 6 dB lower
    const gss::SlotAsset asset = stereoAsset (x, y, sr);
    const double binHz = static_cast<double> (sr) / asset.fftSize;
    auto bandPower = [&] (const std::vector<double>& p, double lo, double hi) {
        double e = 0.0;
        for (std::size_t b = static_cast<std::size_t> (std::ceil (lo / binHz)); b <= static_cast<std::size_t> (hi / binHz); ++b)
            e += p[b];
        return e;
    };
    int channel = 0;
    auto averagePower = [&] (bool withStatic, int steps) {
        gss::TileEngine engine;
        engine.prepare (asset, 6);
        gss::TileSettings s = tileSettings (1.0f, steps, 0.0f);
        s.withStatic = withStatic;
        engine.start (s, 5);
        std::vector<float> l (static_cast<std::size_t> (asset.hop)), r (l.size());
        std::vector<double> power (static_cast<std::size_t> (asset.numBins), 0.0);
        for (int f = 0; f < 40; ++f)
        {
            engine.renderFrame (l.data(), r.data());
            if (f >= 10)
                for (std::size_t b = 0; b < power.size(); ++b)
                    power[b] += static_cast<double> (engine.framePower (channel)[b]);
        }
        return power;
    };
    for (channel = 0; channel < 2; ++channel)
    {
    const auto still = averagePower (true, 0), moved = averagePower (true, 2), noStatic = averagePower (false, 2);
    const auto noStaticStill = averagePower (false, 0);  // unmoved regions too: still only the pitched share
    // Where the noise band would land if it moved with the regions (A major, +2 steps: +3..4 semitones).
    const double stayed = 10.0 * std::log10 (bandPower (moved, 2000.0, 2400.0) / bandPower (still, 2000.0, 2400.0));
    const double wouldMove = 10.0 * std::log10 (bandPower (moved, 2650.0, 3100.0) / bandPower (moved, 2000.0, 2400.0));
    const double tone = 10.0 * std::log10 (bandPower (moved, 545.0, 565.0) / bandPower (still, 430.0, 450.0));
    const double dropped = 10.0 * std::log10 (bandPower (noStatic, 2000.0, 2400.0) / bandPower (moved, 2000.0, 2400.0));
    const double toneKept = 10.0 * std::log10 (bandPower (noStatic, 545.0, 565.0) / bandPower (moved, 545.0, 565.0));
    std::printf ("  tile engine P2: noise band stays %+.2f dB, moved-to band %.1f dB, tone at its target %+.2f dB; "
                 "without the static share noise %.1f dB, tone %+.2f dB\n", stayed, wouldMove, tone, dropped, toneKept);
    // Narrow-band noise has a few peak-like cells that count as pitched and move, and moved
    // cells lose the cross term between their parts; moving the whole noise would give about
    // -10 dB here and about 0 dB in the moved-to band.
    CHECK (stayed > -2.0 && stayed < 0.5);
    CHECK (wouldMove < -8.0);
    CHECK (std::abs (tone) < 1.5);
    const double droppedStill = 10.0 * std::log10 (bandPower (noStaticStill, 2000.0, 2400.0) / bandPower (still, 2000.0, 2400.0));
    std::printf ("  tile engine P2: unmoved, without the static share noise %.1f dB\n", droppedStill);
    // Powers split as amplitudes do: s^2 T and (1 - s)^2 T (a linear split leaves about -18 dB).
    // Unmoved, the pitched cells of this narrow-band noise (about 7 %) stay in the band; giving
    // the whole power to every voice would leave about 0 dB.
    CHECK (dropped < -20.0);
    CHECK (droppedStill < -8.0 && droppedStill > -16.0);
    CHECK (std::abs (toneKept) < 1.0);
    }
}
} // namespace

namespace gss
{
// Test access to one tile's accumulation (declared a friend in TileEngine.h).
struct TileEngineTestAccess
{
    static int numBands (const TileEngine& e) { return static_cast<int> (e.bands.size()); }
    static int bandLo (const TileEngine& e, int q) { return e.bands[static_cast<std::size_t> (q)].lo; }
    static int bandHi (const TileEngine& e, int q) { return e.bands[static_cast<std::size_t> (q)].hi; }
    static float layerWeight (const TileEngine& e, int layer, int q, int b)
    {
        const auto& band = e.bands[static_cast<std::size_t> (q)];
        return e.layerWeights[static_cast<std::size_t> (layer) * e.weightStride + band.weightOffset + static_cast<std::size_t> (b - band.lo)];
    }
    static const float* shiftRatio (const TileEngine& e) { return e.shiftRatio[TileEngine::maxRandomSteps]; }
    // (stage 5d) the frames a layer's band runs late, and its place along frequency.
    static int bandLag (const TileEngine& e, int layer, int q) { return e.bandLag[static_cast<std::size_t> (layer) * TileEngine::maxBands + static_cast<std::size_t> (q)]; }
    static float bandPlace (const TileEngine& e, int q) { return e.bandPlace[static_cast<std::size_t> (q)]; }
    static float strength (const TileEngine& e) { return e.settings.snapStrength; }
    // One tile of `layer` over band q into cleared frame arrays; returns the frame powers.
    static void accumulate (TileEngine& e, int layer, int q, int start, int length, int source, int m, float share,
                            std::vector<float>& left, std::vector<float>& right)
    {
        for (auto* v : { &e.powerLeft, &e.powerRight, &e.loudest })
            std::fill (v->begin(), v->end(), 0.0f);
        std::fill (e.winPayload.begin(), e.winPayload.end(), 0u);
        e.numRecords = 1;
        TileEngine::Tile tile;
        tile.start = start;
        tile.length = length;
        tile.source = source;
        e.accumulateTile (layer, e.bands[static_cast<std::size_t> (q)], tile, m, share, e.settings.layers[static_cast<std::size_t> (layer)], m);
        left.assign (e.powerLeft.begin(), e.powerLeft.end());
        right.assign (e.powerRight.begin(), e.powerRight.end());
    }
};
} // namespace gss

namespace
{
// One tile's accumulation against a per-bin model of P2: with power T and pitched share s, an
// unmoved bin adds T for the owner and s^2 T otherwise; a moved bin adds s^2 T at its moved bin
// (dropped outside the spectrum) and, for the owner, (1 - s)^2 T where it was. Different left and
// right content, tones near both ends of the spectrum, large moves, both band layouts.
void testTileAccumulationModel()
{
    const int sr = 44100, samples = 3 * sr;
    std::vector<float> left (static_cast<std::size_t> (samples)), right (left.size());
    std::mt19937 rng (41);
    std::normal_distribution<float> gauss (0.0f, 0.03f);
    for (int i = 0; i < samples; ++i)
    {
        const double t = static_cast<double> (i) / sr;
        const double tones = 0.2 * std::sin (6.283185307179586 * 440.0 * t) + 0.1 * std::sin (6.283185307179586 * 1234.0 * t)
                           + 0.05 * std::sin (6.283185307179586 * 19000.0 * t) + 0.05 * std::sin (6.283185307179586 * 21000.0 * t) + 0.1;
        left[static_cast<std::size_t> (i)] = static_cast<float> (tones) + gauss (rng);
        right[static_cast<std::size_t> (i)] = static_cast<float> (0.5 * tones + 0.08 * std::sin (6.283185307179586 * 700.0 * t)) + 2.0f * gauss (rng);
    }
    const gss::SlotAsset a = stereoAsset (left, right, sr);
    const auto nb = static_cast<std::size_t> (a.numBins);
    int checked = 0, wrong = 0;
    for (float shape : { 1.0f, 0.6f })
        for (int steps : { 0, 2, -9, 14 })
            for (float strength : { 0.0f, 0.6f, 1.0f })
                for (bool withStatic : { true, false })
                {
                    gss::TileEngine engine;
                    engine.prepare (a, 6);
                    gss::TileSettings s = tileSettings (shape, steps, strength);
                    s.withStatic = withStatic;
                    engine.start (s, 3);
                    const int bands = gss::TileEngineTestAccess::numBands (engine);
                    for (int q : { 0, bands / 3, bands - 1 })
                    {
                        const int layer = (q + steps + 20) % 6;
                        const int start = 4, length = 9, source = a.numFrames / 2, m = 7;
                        const float share = 0.37f;
                        std::vector<float> outL, outR;
                        gss::TileEngineTestAccess::accumulate (engine, layer, q, start, length, source, m, share, outL, outR);
                        // Model.
                        const int srcM = source + m - start;
                        const float h = a.H[static_cast<std::size_t> (layer) * static_cast<std::size_t> (a.numFrames) + static_cast<std::size_t> (srcM)];
                        const float gain = share * h * h;
                        const std::uint32_t first = a.regionStart[static_cast<std::size_t> (srcM)];
                        const int count = static_cast<int> (a.regionStart[static_cast<std::size_t> (srcM) + 1] - first);
                        std::vector<std::int16_t> deltas (static_cast<std::size_t> (count));
                        gss::computeRegionDeltas (a.regionHz.data() + first, a.regionPc.data() + first, a.regionCorrection.data() + first,
                                                  count, gss::TileEngineTestAccess::shiftRatio (engine), gss::TileEngineTestAccess::strength (engine),
                                                  static_cast<float> (a.fftSize) / static_cast<float> (a.sampleRate), deltas.data());
                        std::vector<double> modelL (nb, 0.0), modelR (nb, 0.0);
                        int region = 0;
                        for (int b = gss::TileEngineTestAccess::bandLo (engine, q); b < gss::TileEngineTestAccess::bandHi (engine, q); ++b)
                        {
                            while (region + 1 < count && a.regionLo[first + static_cast<std::uint32_t> (region) + 1] <= b)
                                ++region;
                            const int d = deltas[static_cast<std::size_t> (region)];
                            const float g = gain * gss::TileEngineTestAccess::layerWeight (engine, layer, q, b);
                            const float ml = gss::dsp::halfToFloat (a.magnitudeFrame (0, srcM)[b]), mr = gss::dsp::halfToFloat (a.magnitudeFrame (1, srcM)[b]);
                            const double tL = g * (ml * ml), tR = g * (mr * mr);
                            const double sh = a.pitchedShareFrame (srcM)[b] / 255.0;
                            const double p = sh * sh, st = (1.0 - sh) * (1.0 - sh);
                            const auto at = static_cast<std::size_t> (b);
                            if (d == 0)
                            {
                                modelL[at] += withStatic ? tL : tL * p;
                                modelR[at] += withStatic ? tR : tR * p;
                                continue;
                            }
                            if (b + d >= 0 && b + d < a.numBins)
                            {
                                modelL[static_cast<std::size_t> (b + d)] += tL * p;
                                modelR[static_cast<std::size_t> (b + d)] += tR * p;
                            }
                            if (withStatic)
                            {
                                modelL[at] += tL * st;
                                modelR[at] += tR * st;
                            }
                        }
                        double scale = 0.0;
                        for (std::size_t b = 0; b < nb; ++b)
                            scale = std::fmax (scale, std::fmax (modelL[b], modelR[b]));
                        for (std::size_t b = 0; b < nb + 8; ++b)
                        {
                            const double l = b < nb ? modelL[b] : 0.0, r = b < nb ? modelR[b] : 0.0;
                            ++checked;
                            if (std::abs (outL[b] - l) > 1e-5 * scale + 1e-30 || std::abs (outR[b] - r) > 1e-5 * scale + 1e-30)
                                ++wrong;
                        }
                    }
                }
    std::printf ("  tile accumulation vs per-bin model: %d of %d bins differ\n", wrong, checked);
    CHECK (wrong == 0);
}

// Every frame of the asset made equal to frame m0 (a frozen sound), so all tiles read the same.
void freezeAsset (gss::SlotAsset& a, int m0)
{
    const auto nb = static_cast<std::size_t> (a.numBins);
    for (int c = 0; c < 2; ++c)
        for (int m = 0; m < a.numFrames; ++m)
        {
            std::copy_n (a.magnitude.begin() + static_cast<std::ptrdiff_t> (a.frameOffset (c, m0)), nb, a.magnitude.begin() + static_cast<std::ptrdiff_t> (a.frameOffset (c, m)));
            std::copy_n (a.phase.begin() + static_cast<std::ptrdiff_t> (a.frameOffset (c, m0)), nb, a.phase.begin() + static_cast<std::ptrdiff_t> (a.frameOffset (c, m)));
        }
    for (int m = 0; m < a.numFrames; ++m)
        std::copy_n (a.pitchedShare.begin() + static_cast<std::ptrdiff_t> (static_cast<std::size_t> (m0) * nb), nb,
                     a.pitchedShare.begin() + static_cast<std::ptrdiff_t> (static_cast<std::size_t> (m) * nb));
    for (int k = 0; k < a.numLayers; ++k)
        for (int m = 0; m < a.numFrames; ++m)
        {
            a.H[static_cast<std::size_t> (k * a.numFrames + m)] = a.H[static_cast<std::size_t> (k * a.numFrames + m0)];
            a.layerEnergy[static_cast<std::size_t> (k * a.numFrames + m)] = a.layerEnergy[static_cast<std::size_t> (k * a.numFrames + m0)];
        }
    for (int m = 0; m < a.numFrames; ++m)
        a.frameEnergy[static_cast<std::size_t> (m)] = a.frameEnergy[static_cast<std::size_t> (m0)];
    a.loudness = -1.0;  // (changed: measured again when needed)
    const std::uint32_t first = a.regionStart[static_cast<std::size_t> (m0)], last = a.regionStart[static_cast<std::size_t> (m0) + 1];
    const auto count = last - first;
    auto copyRows = [&] (auto& v) {
        auto row = std::vector<typename std::decay_t<decltype (v)>::value_type> (v.begin() + first, v.begin() + last);
        v.clear();
        for (int m = 0; m < a.numFrames; ++m)
            v.insert (v.end(), row.begin(), row.end());
    };
    copyRows (a.regionLo);
    copyRows (a.regionPc);
    copyRows (a.regionCorrection);
    copyRows (a.regionHz);
    copyRows (a.regionNoiseCorrection);
    a.regionPrev.assign (static_cast<std::size_t> (count) * static_cast<std::size_t> (a.numFrames), 0);
    for (int m = 0; m < a.numFrames; ++m)
        for (std::uint32_t r = 0; r < count; ++r)
            a.regionPrev[static_cast<std::size_t> (m) * count + r] = static_cast<std::int16_t> (m == 0 ? -1 : static_cast<int> (r));
    for (int m = 0; m <= a.numFrames; ++m)
        a.regionStart[static_cast<std::size_t> (m)] = static_cast<std::uint32_t> (m) * count;
    a.maxRegionsPerFrame = static_cast<int> (count);
}

// The owner's unmoved frame power is the source's exactly, also where cells are partly pitched
// (the cross term between the pitched and static parts stays), and a static stationary partial
// keeps its level whatever the steps (it is advanced at its own frequency, not the moved one).
void testTileEngineStaticLevel()
{
    const int sr = 44100, samples = 3 * sr;
    std::vector<float> x (static_cast<std::size_t> (samples));
    std::mt19937 rng (6);
    std::normal_distribution<float> gauss (0.0f, 0.05f);
    for (int i = 0; i < samples; ++i)
        x[static_cast<std::size_t> (i)] = 0.2f * static_cast<float> (std::sin (6.283185307179586 * 440.0 * i / sr)) + gauss (rng);
    const float* channels[2] = { x.data(), x.data() };
    gss::SlotAsset frozen = gss::buildSlotAsset (channels, 2, samples, sr, gss::Key { 9, gss::Mode::major }, engineOptions (1));
    freezeAsset (frozen, frozen.numFrames / 2);
    CHECK (gss::validateSlotAsset (frozen).empty());
    int mixed = 0;
    for (int b = 0; b < frozen.numBins; ++b)
        mixed += frozen.pitchedShareFrame (0)[b] > 20 && frozen.pitchedShareFrame (0)[b] < 235;
    double source = 0.0;
    for (int c = 0; c < 2; ++c)
        for (int b = 0; b < frozen.numBins; ++b)
        {
            const double v = gss::dsp::halfToFloat (frozen.magnitudeFrame (c, 0)[b]) * frozen.W[static_cast<std::size_t> (b)] * frozen.H[0];
            source += v * v;
        }
    double worst = 0.0;
    gss::TileEngine engine;
    engine.prepare (frozen, 1);
    engine.start (tileSettings (1.0f, 0, 0.0f), 8);
    std::vector<float> l (static_cast<std::size_t> (frozen.hop)), r (l.size());
    for (int f = 0; f < 30; ++f)
    {
        engine.renderFrame (l.data(), r.data());
        double power = 0.0;
        for (int b = 0; b < frozen.numBins; ++b)
            power += static_cast<double> (engine.framePower (0)[b]) + engine.framePower (1)[b];
        if (f >= 5)
            worst = std::fmax (worst, std::abs (power / source - 1.0));
    }
    std::printf ("  frozen noise + tone (%d partly pitched bins), unmoved: frame power within %.3f %%\n", mixed, 100.0 * worst);
    CHECK (mixed > 100);
    CHECK (worst < 0.005);

    // A tone made all static: it stays at 440 Hz with its level for any steps.
    const auto tone = sine (440.0, sr, 4 * sr, 0.3f);
    gss::SlotAsset still = stereoAsset (tone, tone, sr);
    std::fill (still.pitchedShare.begin(), still.pitchedShare.end(), std::uint8_t { 0 });
    auto levelAt440 = [&] (int steps) {
        const Render out = render (still, tileSettings (1.0f, steps, 0.0f), 40);
        const int n = 32768;
        gss::dsp::RealFft fft (n);
        std::vector<float> frame (static_cast<std::size_t> (n));
        const std::size_t offset = out.left.size() - static_cast<std::size_t> (n);
        for (int i = 0; i < n; ++i)
            frame[static_cast<std::size_t> (i)] = out.left[offset + static_cast<std::size_t> (i)] * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * i / n));
        std::vector<std::complex<float>> spec (static_cast<std::size_t> (fft.numBins()));
        fft.forward (frame.data(), spec.data());
        double e = 0.0;
        for (std::size_t b = static_cast<std::size_t> (435.0 * n / sr); b <= static_cast<std::size_t> (445.0 * n / sr); ++b)
            e += std::norm (spec[b]);
        return 10.0 * std::log10 (e);
    };
    const double base = levelAt440 (0);
    double spread = 0.0;
    for (int steps : { 1, 2, -2, 7 })
        spread = std::fmax (spread, std::abs (levelAt440 (steps) - base));
    std::printf ("  a static tone over steps +1, +2, -2, +7: level within %.2f dB of unmoved\n", spread);
    CHECK (spread < 0.5);
}
// A voice's time-domain path: one layer stream per layer, rendered ahead of the grains as
// the grain engine asks, and the grain engine reading them.
struct GrainVoice
{
    std::vector<gss::LayerStream> streams;
    gss::GrainEngine engine;
    std::vector<gss::GrainSource> sources;
    const gss::SlotAsset* asset = nullptr;

    GrainVoice (const gss::SlotAsset& a, const gss::GrainSettings& s, std::uint64_t seed, const gss::LayerStreamSettings& stream = {})
        : streams (static_cast<std::size_t> (a.numLayers)), sources (streams.size()), asset (&a)
    {
        engine.prepare (a.sampleRate, a.numLayers);
        engine.start (s, seed, a.numLayers);
        for (int k = 0; k < a.numLayers; ++k)
        {
            auto& st = streams[static_cast<std::size_t> (k)];
            st.prepare (a, k, 1 << 17);
            const double from = engine.earliestSourceSecond (k) - 0.1;
            st.start (stream, static_cast<int> (std::floor (from * a.sampleRate / a.hop)) - 2);
        }
    }

    void render (float* left, float* right, int count)
    {
        for (int done = 0; done < count;)
        {
            const int block = std::min (512, count - done);
            for (int k = 0; k < asset->numLayers; ++k)
            {
                auto& st = streams[static_cast<std::size_t> (k)];
                const double needed = engine.latestSourceSecond (k, block / static_cast<double> (asset->sampleRate)) * asset->sampleRate + 8;
                while (static_cast<double> (st.readyEnd()) < needed)
                    st.renderFrame();
                sources[static_cast<std::size_t> (k)] = st.grainSource();
            }
            engine.render (sources.data(), left + done, right + done, block);
            done += block;
        }
    }
};

double bandEnergy (const std::vector<float>& x, int sr, double lo, double hi, double& total)
{
    const int n = 65536;
    gss::dsp::RealFft fft (n);
    std::vector<float> frame (static_cast<std::size_t> (n));
    const std::size_t offset = x.size() - static_cast<std::size_t> (n);
    for (int i = 0; i < n; ++i)
        frame[static_cast<std::size_t> (i)] = x[offset + static_cast<std::size_t> (i)] * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * i / n));
    std::vector<std::complex<float>> spec (static_cast<std::size_t> (fft.numBins()));
    fft.forward (frame.data(), spec.data());
    double band = 0.0;
    total = 0.0;
    for (std::size_t b = 0; b < spec.size(); ++b)
    {
        total += std::norm (spec[b]);
        const double hz = static_cast<double> (b) * sr / n;
        if (hz >= lo && hz < hi)
            band += std::norm (spec[b]);
    }
    return band;
}

// A steady tone through layer streams and grains: right pitch, level 0.375 x the summed layer
// power (incoherent Hann grains, 1 / sqrt(overlap)); octaves and reversed grains.
void testGrainVoice()
{
    const int sr = 44100;
    const auto tone = sine (440.0, sr, 8 * sr, 0.3f), toneRight = sine (440.0, sr, 8 * sr, 0.2f, 1.0);
    const gss::SlotAsset asset = stereoAsset (tone, toneRight, sr);
    // The layer streams' own power over the same span (unmoved).
    double layerPower = 0.0;
    {
        gss::LayerStreamSettings still;
        still.snapStrength = 0.0f;
        const LayerRender sum = renderLayers (asset, still, 60, 40, 1);  // layer 0 only, for the shape of the call
        (void) sum;
        for (int k = 0; k < asset.numLayers; ++k)
        {
            gss::LayerStream st;
            st.prepare (asset, k, 1 << 17);
            st.start (still, 60);
            for (int f = 0; f < 40; ++f)
                st.renderFrame();
            std::vector<float> l (static_cast<std::size_t> (st.readyEnd() - st.validFrom())), r (l.size());
            st.read (st.validFrom(), static_cast<int> (l.size()), l.data(), r.data());
            double p = 0.0;
            for (std::size_t i = 0; i < l.size(); ++i)
                p += static_cast<double> (l[i]) * l[i] + static_cast<double> (r[i]) * r[i];
            layerPower += p / static_cast<double> (l.size());
        }
    }
    gss::LayerStreamSettings still;
    still.snapStrength = 0.0f;
    auto run = [&] (const gss::GrainSettings& s, std::uint64_t seed) {
        GrainVoice voice (asset, s, seed, still);
        Render out { std::vector<float> (static_cast<std::size_t> (4 * sr)), {} };
        out.right.resize (out.left.size());
        voice.render (out.left.data(), out.right.data(), static_cast<int> (out.left.size()));
        return out;
    };
    gss::GrainSettings s;
    s.startSec = 2.0;
    const Render plain = run (s, 1);
    double power = 0.0;
    for (std::size_t i = static_cast<std::size_t> (sr); i < plain.left.size(); ++i)
        power += static_cast<double> (plain.left[i]) * plain.left[i] + static_cast<double> (plain.right[i]) * plain.right[i];
    power /= static_cast<double> (plain.left.size() - static_cast<std::size_t> (sr));
    const double levelDb = 10.0 * std::log10 (power / (0.375 * layerPower));
    // 30 ms grains spread a tone over about +-70 Hz: look at the energy around it.
    double whole = 0.0;
    const double around = bandEnergy (plain.left, sr, 300.0, 580.0, whole) / whole;
    std::printf ("  grains: %.4f of the energy within 300..580 Hz, level %+.2f dB against 0.375 x the layer power\n", around, levelDb);
    CHECK (around > 0.99);
    CHECK (std::abs (levelDb) < 1.5);

    gss::GrainSettings octaves = s;
    octaves.octaveProbability = 1.0f;
    const Render oct = run (octaves, 2);
    double total = 0.0;
    const double at440 = bandEnergy (oct.left, sr, 420.0, 460.0, total);
    const double at220 = bandEnergy (oct.left, sr, 200.0, 240.0, total), at880 = bandEnergy (oct.left, sr, 840.0, 920.0, total);
    std::printf ("  grains, all octaves: 220 Hz %.2f, 440 Hz %.4f, 880 Hz %.2f of the energy\n", at220 / total, at440 / total, at880 / total);
    CHECK (at440 / total < 0.01 && at220 / total > 0.2 && at880 / total > 0.2);

    gss::GrainSettings backwards = s;
    backwards.reverseProbability = 1.0f;
    const Render rev = run (backwards, 3);
    CHECK (bandEnergy (rev.left, sr, 300.0, 580.0, whole) / whole > 0.99);

    // Same seed, same output; another seed, another output.
    const Render again = run (s, 1), other = run (s, 9);
    CHECK (again.left == plain.left && again.right == plain.right);
    CHECK (other.left != plain.left);
}

// Envelopes, skew, gains and the fractional read, on hand-made sources.
void testGrainEngineDetails()
{
    const int sr = 48000;
    gss::GrainEngine engine;
    engine.prepare (sr, 2);
    // Tables: zero ends, unit peak, equal power after their gains.
    double hannPower = 0.0;
    for (int shape = 0; shape < 5; ++shape)
    {
        const auto e = static_cast<gss::GrainEnvelope> (shape);
        const float* t = engine.envelopeTable (e);
        float top = 0.0f;
        double power = 0.0;
        for (int i = 0; i <= gss::GrainEngine::envelopePoints; ++i)
        {
            top = std::max (top, t[i]);
            power += static_cast<double> (t[i]) * t[i];
        }
        power *= static_cast<double> (engine.envelopeGain (e)) * engine.envelopeGain (e);
        if (shape == 0)
            hannPower = power;
        CHECK (t[0] < 1e-3f && t[gss::GrainEngine::envelopePoints] < 1e-3f && std::abs (top - 1.0f) < 1e-3f);
        CHECK (std::abs (power / hannPower - 1.0) < 1e-3);
    }

    // An all-ones source and sparse grains: the output is the envelopes themselves.
    std::vector<float> ones (1 << 18, 1.0f);
    gss::GrainSource source;
    source.ring[0] = ones.data();
    source.ring[1] = ones.data();
    source.mask = ones.size() - 1;
    source.validFrom = 0;
    source.readyEnd = static_cast<std::int64_t> (ones.size());
    auto firstGrainPeak = [&] (gss::GrainEnvelope shape, float skew) {
        gss::GrainSettings s;
        s.overlap = 0.05f;  // a grain every 0.6 s
        s.lengthJitter = 0.0f;
        s.envelope = shape;
        s.skew = skew;
        s.startSec = 1.0;
        s.preroll = false;  // whole grains only (a pre-rolled one starts part-way through)
        engine.start (s, 4, 1);
        std::vector<float> l (static_cast<std::size_t> (3 * sr), 0.0f), r (l.size(), 0.0f);
        engine.render (&source, l.data(), r.data(), static_cast<int> (l.size()));
        std::size_t first = 0;
        while (first < l.size() && l[first] == 0.0f)
            ++first;
        std::size_t last = first;
        while (last < l.size() && l[last] != 0.0f)
            ++last;
        const auto peakAt = static_cast<std::size_t> (std::max_element (l.begin() + static_cast<std::ptrdiff_t> (first), l.begin() + static_cast<std::ptrdiff_t> (last)) - l.begin());
        return static_cast<double> (peakAt - first) / static_cast<double> (last - first);
    };
    const double mid = firstGrainPeak (gss::GrainEnvelope::smooth, 0.0f), late = firstGrainPeak (gss::GrainEnvelope::smooth, 1.0f);
    const double early = firstGrainPeak (gss::GrainEnvelope::smooth, -1.0f), hit = firstGrainPeak (gss::GrainEnvelope::percussive, 0.0f);
    const double swell = firstGrainPeak (gss::GrainEnvelope::reversed, 0.0f);
    std::printf ("  grain envelope peaks: smooth %.2f, skew +1 %.2f, skew -1 %.2f, percussive %.2f, reversed %.2f\n", mid, late, early, hit, swell);
    CHECK (std::abs (mid - 0.5) < 0.02 && std::abs (late - 0.9) < 0.02 && std::abs (early - 0.1) < 0.02);
    CHECK (hit < 0.15 && swell > 0.85);

    // Fractional reads: a 1 kHz tone stored at half the rate comes out clean at 1 kHz.
    std::vector<float> half (1 << 18);
    for (std::size_t i = 0; i < half.size(); ++i)
        half[i] = static_cast<float> (std::sin (6.283185307179586 * 1000.0 * static_cast<double> (i) / (sr / 2.0)));
    gss::GrainSource decimated = source;
    decimated.ring[0] = half.data();
    decimated.ring[1] = half.data();
    decimated.mask = half.size() - 1;
    decimated.rate = 0.5;
    decimated.readyEnd = static_cast<std::int64_t> (half.size());
    gss::GrainSettings s;
    s.startSec = 1.0;
    s.speed = 0.0;
    engine.start (s, 5, 1);
    std::vector<float> l (static_cast<std::size_t> (2 * sr), 0.0f), r (l.size(), 0.0f);
    engine.render (&decimated, l.data(), r.data(), static_cast<int> (l.size()));
    double total = 0.0;
    const double near = bandEnergy (l, sr, 850.0, 1150.0, total);
    std::printf ("  grains from a half-rate source: %.5f of the energy within 850..1150 Hz\n", near / total);
    CHECK (near / total > 0.995);

    // A source whose valid range is shorter than a grain: no grains, no reads outside.
    gss::GrainSource tiny = source;
    tiny.validFrom = 1000;
    tiny.readyEnd = 1010;
    engine.start (s, 6, 1);
    std::fill (l.begin(), l.end(), 0.0f);
    engine.render (&tiny, l.data(), r.data(), 4800);
    CHECK (std::all_of (l.begin(), l.begin() + 4800, [] (float v) { return v == 0.0f; }));
    CHECK (engine.activeGrains() == 0);
}
// The time engine's sub-band layout: powers add up to one at every bin, contiguous bands,
// synthesis sizes with room for interpolation, band counts per grain shape.
void testTimeBandLayout()
{
    const int sr = 44100, n = 8192, numBins = n / 2 + 1;
    for (float shape : { 0.0f, 0.2f, 0.4f, 0.5f, 0.6f })
    {
        gss::TimeBandLayout layout;
        layout.build (sr, n, gss::timeBandSemitones (shape));
        std::vector<double> power (static_cast<std::size_t> (numBins), 0.0);
        bool sizes = true;
        for (const auto& band : layout.bands)
        {
            for (int k = band.lo; k < band.hi; ++k)
            {
                const double w = layout.fullBand() ? 1.0 : layout.weights[band.weightOffset + static_cast<std::size_t> (k - band.lo)];
                power[static_cast<std::size_t> (k)] += w * w;
            }
            sizes = sizes && (band.fftSize == n || band.fftSize >= 4 * band.hi) && band.fftSize >= 32 && band.fftSize <= n;
        }
        double worst = 0.0;
        for (double p : power)
            worst = std::fmax (worst, std::abs (p - 1.0));
        std::printf ("  time bands, shape %.1f: %zu bands, powers add up within %.1e\n", shape, layout.bands.size(), worst);
        CHECK (worst < 1e-6 && sizes);
        CHECK ((shape == 0.0f) == (layout.bands.size() == 1));
    }
}

// Decimated band synthesis is exact: each band's ring equals the same band synthesised at the
// full rate, at the decimated sample positions; the bands' powers add up to the layer's.
void testLayerStreamBands()
{
    const int sr = 44100, samples = 4 * sr;
    std::vector<float> nl (static_cast<std::size_t> (samples)), nr (nl.size());
    std::mt19937 rng (13);
    std::normal_distribution<float> gauss (0.0f, 0.1f);
    for (int i = 0; i < samples; ++i)
    {
        const float tone = 0.2f * static_cast<float> (std::sin (6.283185307179586 * 330.0 * i / sr));
        nl[static_cast<std::size_t> (i)] = gauss (rng) + tone;
        nr[static_cast<std::size_t> (i)] = gauss (rng) - tone;
    }
    const gss::SlotAsset asset = stereoAsset (nl, nr, sr);
    gss::TimeBandLayout bands;
    bands.build (sr, asset.fftSize, gss::timeBandSemitones (0.4f));
    gss::TimeBandLayout fullRate = bands;
    for (auto& band : fullRate.bands)
        band.fftSize = asset.fftSize;
    gss::LayerStreamSettings s;
    s.steps = 2;
    gss::LayerStream decimated, reference, whole;
    decimated.prepare (asset, 2, 1 << 15, gss::timeBandSemitones (0.6f));
    reference.prepare (asset, 2, 1 << 15, 1.0f);  // rings for any layout, also the full-rate one
    whole.prepare (asset, 2, 1 << 15);
    decimated.start (s, 10, &bands);
    reference.start (s, 10, &fullRate);
    whole.start (s, 10);
    CHECK (decimated.numBands() == static_cast<int> (bands.bands.size()) && reference.numBands() == decimated.numBands());
    for (int f = 0; f < 40; ++f)
    {
        decimated.renderFrame();
        reference.renderFrame();
        whole.renderFrame();
    }
    double worst = 0.0, scale = 0.0, bandPower = 0.0;
    for (int b = 0; b < decimated.numBands(); ++b)
    {
        const gss::GrainSource d = decimated.grainSource (b), r = reference.grainSource (b);
        const auto down = static_cast<std::int64_t> (std::lround (1.0 / d.rate));
        CHECK (d.readyEnd * down == r.readyEnd && d.validFrom * down >= r.validFrom);
        double p = 0.0;
        std::int64_t count = 0;
        for (std::int64_t q = d.validFrom; q < d.readyEnd; ++q)
            for (int c = 0; c < 2; ++c)
            {
                const float dv = ringSample (d, c, q);
                const float rv = ringSample (r, c, q * down);
                worst = std::fmax (worst, std::abs (dv - rv));
                scale = std::fmax (scale, std::abs (rv));
                p += static_cast<double> (dv) * dv;
                ++count;
            }
        bandPower += p / static_cast<double> (count) * 2.0;
    }
    const gss::GrainSource w = whole.grainSource();
    double wholePower = 0.0;
    for (std::int64_t q = w.validFrom; q < w.readyEnd; ++q)
        for (int c = 0; c < 2; ++c)
            wholePower += static_cast<double> (ringSample (w, c, q)) * ringSample (w, c, q);
    wholePower /= static_cast<double> (w.readyEnd - w.validFrom);
    std::printf ("  band streams: decimated vs full-rate bands within %.1e of the peak; band powers %+.3f dB against the layer\n",
                 worst / scale, 10.0 * std::log10 (bandPower / wholePower));
    CHECK (worst < 2e-3 * scale);  // both round to half precision (a step of up to 1e-3 of the value)
    CHECK (std::abs (10.0 * std::log10 (bandPower / wholePower)) < 0.2);
}

// Grains over sub-bands (grain shape 0.4): right level and pitch from the decimated band rings.
void testGrainVoiceBands()
{
    const int sr = 44100;
    const auto tone = sine (440.0, sr, 8 * sr, 0.3f);
    const gss::SlotAsset asset = stereoAsset (tone, tone, sr);
    gss::TimeBandLayout bands;
    bands.build (sr, asset.fftSize, gss::timeBandSemitones (0.4f));
    const int numBands = static_cast<int> (bands.bands.size());
    gss::GrainSettings s;
    s.shape = 0.4f;
    s.startSec = 2.0;
    gss::LayerStreamSettings still;
    still.snapStrength = 0.0f;
    gss::GrainEngine engine;
    engine.prepare (sr, asset.numLayers * numBands);
    engine.start (s, 3, asset.numLayers * numBands);
    std::vector<gss::LayerStream> streams (static_cast<std::size_t> (asset.numLayers));
    std::vector<gss::GrainSource> sources (static_cast<std::size_t> (asset.numLayers * numBands));
    for (int k = 0; k < asset.numLayers; ++k)
    {
        streams[static_cast<std::size_t> (k)].prepare (asset, k, 1 << 16, gss::timeBandSemitones (0.6f));
        streams[static_cast<std::size_t> (k)].start (still, static_cast<int> ((engine.earliestSourceSecond (0) - 0.2) * sr / asset.hop) - 2, &bands);
    }
    std::vector<float> l (static_cast<std::size_t> (4 * sr), 0.0f), r (l.size(), 0.0f);
    for (int done = 0; done < static_cast<int> (l.size());)
    {
        const int block = std::min (512, static_cast<int> (l.size()) - done);
        for (int k = 0; k < asset.numLayers; ++k)
        {
            auto& st = streams[static_cast<std::size_t> (k)];
            while (static_cast<double> (st.readyEnd()) < engine.latestSourceSecond (k * numBands, block / static_cast<double> (sr)) * sr + 8)
                st.renderFrame();
            for (int b = 0; b < numBands; ++b)
                sources[static_cast<std::size_t> (k * numBands + b)] = st.grainSource (b);
        }
        engine.render (sources.data(), l.data() + done, r.data() + done, block);
        done += block;
    }
    // The layers' full-band power over the same kind of span.
    double layerPower = 0.0;
    for (int k = 0; k < asset.numLayers; ++k)
    {
        gss::LayerStream st;
        st.prepare (asset, k, 1 << 16);
        st.start (still, 60);
        for (int f = 0; f < 40; ++f)
            st.renderFrame();
        std::vector<float> a (static_cast<std::size_t> (st.readyEnd() - st.validFrom())), c (a.size());
        st.read (st.validFrom(), static_cast<int> (a.size()), a.data(), c.data());
        double p = 0.0;
        for (std::size_t i = 0; i < a.size(); ++i)
            p += static_cast<double> (a[i]) * a[i] + static_cast<double> (c[i]) * c[i];
        layerPower += p / static_cast<double> (a.size());
    }
    double power = 0.0;
    for (std::size_t i = static_cast<std::size_t> (sr); i < l.size(); ++i)
        power += static_cast<double> (l[i]) * l[i] + static_cast<double> (r[i]) * r[i];
    power /= static_cast<double> (l.size() - static_cast<std::size_t> (sr));
    double total = 0.0;
    const double around = bandEnergy (l, sr, 380.0, 500.0, total) / total;
    const double levelDb = 10.0 * std::log10 (power / (0.375 * layerPower));
    std::printf ("  grains over %d sub-bands: %.4f of the energy within 380..500 Hz, level %+.2f dB\n", numBands, around, levelDb);
    CHECK (around > 0.99);
    CHECK (std::abs (levelDb) < 1.5);
}
// A hand-made source over a ring of `values` (both channels), valid over [from, to).
gss::GrainSource ringSource (const std::vector<float>& values, std::int64_t from, std::int64_t to, double rate = 1.0)
{
    gss::GrainSource s;
    s.ring[0] = values.data();
    s.ring[1] = values.data();
    s.mask = values.size() - 1;
    s.rate = rate;
    s.validFrom = from;
    s.readyEnd = to;
    return s;
}

// The fours (dsp/Simd4.h): each operation against what it means, lane by lane, on whichever
// instructions this build has for them (SSE on x86, NEON on arm64: the same test on both is
// what makes a loop written on them mean the same on both).
void testSimd4()
{
#if GSS_HAVE_SIMD4_OPS
    namespace s4 = gss::dsp::simd4;
    std::mt19937 rng (4);
    std::uniform_real_distribution<float> uni (-1000.0f, 1000.0f), small (-4.0f, 4.0f);
    std::uniform_int_distribution<std::int32_t> any (std::numeric_limits<std::int32_t>::min(), std::numeric_limits<std::int32_t>::max());
    int wrong = 0;
    const auto same = [] (float a, float b) { return std::memcmp (&a, &b, sizeof a) == 0; };
    for (int trial = 0; trial < 20000; ++trial)
    {
        float a[4], b[4], c[4], out[4];
        std::int32_t ia[4], ib[4], io[4];
        for (int k = 0; k < 4; ++k)
        {
            // (now and then values on a grid: halves, ties, whole numbers)
            a[k] = trial % 3 == 0 ? std::round (small (rng) * 2.0f) * 0.5f : uni (rng);
            b[k] = trial % 5 == 0 ? a[k] : uni (rng);
            c[k] = small (rng);
            ia[k] = any (rng);
            ib[k] = trial % 4 == 0 ? ia[k] : any (rng);
        }
        const s4::f4 va = s4::load (a), vb = s4::load (b), vc = s4::load (c);
        const s4::i4 wa = s4::iload (ia), wb = s4::iload (ib);
        const auto floats = [&] (s4::f4 v, auto&& meant) {
            s4::store (out, v);
            for (int k = 0; k < 4; ++k)
                wrong += same (out[k], meant (k)) ? 0 : 1;
        };
        const auto ints = [&] (s4::i4 v, auto&& meant) {
            s4::istore (io, v);
            for (int k = 0; k < 4; ++k)
                wrong += io[k] == meant (k) ? 0 : 1;
        };
        floats (s4::set1 (a[0]), [&] (int) { return a[0]; });
        floats (s4::setr (a[0], a[1], a[2], a[3]), [&] (int k) { return a[k]; });
        floats (s4::add (va, vb), [&] (int k) { return a[k] + b[k]; });
        floats (s4::sub (va, vb), [&] (int k) { return a[k] - b[k]; });
        floats (s4::mul (va, vb), [&] (int k) { return a[k] * b[k]; });
        floats (s4::min (va, vb), [&] (int k) { return std::min (a[k], b[k]); });
        floats (s4::max (va, vb), [&] (int k) { return std::max (a[k], b[k]); });
        floats (s4::madd (va, vc, vb), [&] (int k) { return std::fma (a[k], c[k], b[k]); });
        floats (s4::msub (va, vc, vb), [&] (int k) { return std::fma (a[k], c[k], -b[k]); });
        floats (s4::floor (vc), [&] (int k) { return std::floor (c[k]); });
        floats (s4::roundEven (va), [&] (int k) { return std::nearbyint (a[k]); });
        floats (s4::select (s4::less (va, vb), va, vb), [&] (int k) { return a[k] < b[k] ? a[k] : b[k]; });
        floats (s4::select (s4::less (va, vb), vc, vb), [&] (int k) { return a[k] < b[k] ? c[k] : b[k]; });
        floats (s4::select (s4::iequal (wa, wb), va, vb), [&] (int k) { return ia[k] == ib[k] ? a[k] : b[k]; });
        ints (s4::truncated (va), [&] (int k) { return static_cast<std::int32_t> (a[k]); });
        ints (s4::rounded (va), [&] (int k) { return static_cast<std::int32_t> (std::nearbyint (a[k])); });
        floats (s4::toFloat (wa), [&] (int k) { return static_cast<float> (ia[k]); });
        ints (s4::bitsToInt (va), [&] (int k) { std::int32_t bits; std::memcpy (&bits, &a[k], sizeof bits); return bits; });
        floats (s4::bitsToFloat (s4::bitsToInt (va)), [&] (int k) { return a[k]; });
        ints (s4::iset1 (ia[0]), [&] (int) { return ia[0]; });
        ints (s4::isetr (ia[0], ia[1], ia[2], ia[3]), [&] (int k) { return ia[k]; });
        const auto u = [] (std::int32_t v) { return static_cast<std::uint32_t> (v); };
        ints (s4::iadd (wa, wb), [&] (int k) { return static_cast<std::int32_t> (u (ia[k]) + u (ib[k])); });
        ints (s4::isub (wa, wb), [&] (int k) { return static_cast<std::int32_t> (u (ia[k]) - u (ib[k])); });
        ints (s4::iand (wa, wb), [&] (int k) { return ia[k] & ib[k]; });
        ints (s4::ixor (wa, wb), [&] (int k) { return ia[k] ^ ib[k]; });
        ints (s4::imin (wa, wb), [&] (int k) { return std::min (ia[k], ib[k]); });
        const int count = trial % 32;
        ints (s4::shiftLeft (wa, count), [&] (int k) { return static_cast<std::int32_t> (u (ia[k]) << count); });
        ints (s4::shiftRight (wa, count), [&] (int k) { return static_cast<std::int32_t> (u (ia[k]) >> count); });
        floats (s4::flipSign (va, s4::shiftLeft (s4::iand (wa, s4::iset1 (1)), 31)), [&] (int k) { return (ia[k] & 1) != 0 ? -a[k] : a[k]; });

        // Halves, bytes, words; gathers; complex numbers.
        gss::dsp::half h[5];
        std::uint8_t bytes[4];
        std::uint16_t words[4];
        for (int k = 0; k < 5; ++k)
            h[k] = gss::dsp::floatToHalfPortable (small (rng));
        for (int k = 0; k < 4; ++k)
        {
            bytes[k] = static_cast<std::uint8_t> (ia[k] & 0xff);
            words[k] = static_cast<std::uint16_t> (ib[k] & 0xffff);
        }
        floats (s4::loadHalves (h), [&] (int k) { return gss::dsp::halfToFloatPortable (h[k]); });
        gss::dsp::half back[4];
        s4::storeHalves (back, va);
        for (int k = 0; k < 4; ++k)
            wrong += back[k] == gss::dsp::floatToHalf (a[k]) ? 0 : 1;
        ints (s4::loadBytes (bytes), [&] (int k) { return static_cast<std::int32_t> (bytes[k]); });
        ints (s4::loadWords (words), [&] (int k) { return static_cast<std::int32_t> (words[k]); });
        float table[16];
        gss::dsp::half halfTable[17];
        for (int k = 0; k < 16; ++k)
            table[k] = uni (rng);
        for (int k = 0; k < 17; ++k)
            halfTable[k] = gss::dsp::floatToHalfPortable (small (rng));
        const s4::i4 index = s4::iand (wa, s4::iset1 (15));
        floats (s4::gather (table, index), [&] (int k) { return table[ia[k] & 15]; });
        floats (s4::gatherHalves (halfTable, index), [&] (int k) { return gss::dsp::halfToFloatPortable (halfTable[ia[k] & 15]); });
        s4::f4 first, second;
        s4::gatherHalfPairs (halfTable, index, first, second);
        floats (first, [&] (int k) { return gss::dsp::halfToFloatPortable (halfTable[ia[k] & 15]); });
        floats (second, [&] (int k) { return gss::dsp::halfToFloatPortable (halfTable[(ia[k] & 15) + 1]); });
        std::complex<float> z[4];
        s4::storeComplex (z, va, vb);
        for (int k = 0; k < 4; ++k)
            wrong += same (z[k].real(), a[k]) && same (z[k].imag(), b[k]) ? 0 : 1;
        floats (s4::doubledLow (va), [&] (int k) { return a[k / 2]; });
        floats (s4::doubledHigh (va), [&] (int k) { return a[2 + k / 2]; });

        // Eight as two fours: the first four lanes are the first four.
        float e[8], eo[8];
        for (int k = 0; k < 8; ++k)
            e[k] = uni (rng);
        s4::store8 (eo, s4::add (s4::load8 (e), s4::lanes8()));
        for (int k = 0; k < 8; ++k)
            wrong += same (eo[k], e[k] + static_cast<float> (k)) ? 0 : 1;
    }
    // The four-lane cos and sin: every phase, against the one-at-a-time function (whose
    // polynomial it is; fused where that one is not: a last bit or two).
    double worst = 0.0;
    for (std::uint32_t p = 0; p < 65536u; p += 4)
    {
        const std::int32_t four[4] { static_cast<std::int32_t> (p), static_cast<std::int32_t> (p + 1), static_cast<std::int32_t> (p + 2),
                                     static_cast<std::int32_t> ((p + 3) | 0x70000u) };  // (bits above the sixteen: not looked at)
        s4::f4 cosine, sine;
        s4::unitFromPhase (s4::iload (four), cosine, sine);
        float c[4], s[4];
        s4::store (c, cosine);
        s4::store (s, sine);
        for (int k = 0; k < 4; ++k)
        {
            float rc, rs;
            gss::dsp::unitFromPhase (p + static_cast<std::uint32_t> (k), rc, rs);
            worst = std::max ({ worst, static_cast<double> (std::abs (c[k] - rc)), static_cast<double> (std::abs (s[k] - rs)) });
        }
    }
    std::printf ("  fours (%s): %d lanes wrong in 20000 rounds of every operation; cos and sin within %.1e of the one-at-a-time ones\n",
                 GSS_SIMD4_NEON ? "NEON" : "SSE", wrong, worst);
    CHECK (wrong == 0 && worst < 1.0e-6);
#else
    std::printf ("  fours: not in this build (no AVX2, no arm64)\n");
#endif
}

// The grains by two fours (GrainEngine's loop for arm64) against the loop of eight (AVX2) where a
// build has both: the same bits; and against the per-sample code, as near as the loop of eight
// is. Every kind of grain the kernel has a branch for: whole samples and interpolated, forwards
// and back, float rings and half ones, across a small ring's end, placed, moving, fading in
// late, with the dark path and the room's sends.
void testGrainFours()
{
    const int sr = 48000;
    std::mt19937 rng (404);
    std::uniform_real_distribution<float> uni (-1.0f, 1.0f);
    const std::size_t size = 1 << 16;
    std::vector<float> noise (size);
    for (float& v : noise)
        v = uni (rng);
    std::vector<gss::dsp::half> ring16 (size + 16);
    std::vector<float> asFloat (size);
    for (std::size_t i = 0; i < size; ++i)
    {
        ring16[i] = gss::dsp::floatToHalf (noise[i]);
        asFloat[i] = gss::dsp::halfToFloat (ring16[i]);
    }
    for (std::size_t i = 0; i < 16; ++i)
        ring16[size + i] = ring16[i];

    struct Kind
    {
        const char* name;
        std::function<void (gss::GrainEngine&)> set;
        bool room = false;
    };
    const std::vector<Kind> kinds {
        { "as they are", [] (gss::GrainEngine&) {} },
        { "placed", [] (gss::GrainEngine& e) { e.setPlace (0, { -0.6f, 0.7f, 0.5f }); } },
        { "moving", [] (gss::GrainEngine& e) {
             e.setPlace (0, { 0.3f, 0.5f, 0.6f });
             gss::GrainMotion m;
             m.kind = gss::Motion::orbit;
             m.amount = 1.0f;
             e.setMotion (0, m, 0.5f);
         } },
        { "late", [] (gss::GrainEngine& e) { e.setLag (0, 0.05); } },
        { "placed and late", [] (gss::GrainEngine& e) {
             e.setPlace (0, { 0.5f, 0.9f, 0.3f });
             e.setLag (0, 0.03);
         } },
        { "in the room", [] (gss::GrainEngine& e) {
             e.setPlace (0, { -0.2f, 0.6f, 0.8f });
             gss::GrainMotion m;
             m.kind = gss::Motion::swing;
             m.amount = 0.8f;
             e.setMotion (0, m, 0.5f);
             gss::Room room;
             room.fog.thicken = 0.7f;
             room.strings.amount = 0.6f;
             room.panes[0].density = 0.8f;
             room.panes[0].x = -0.2f;
             room.panes[0].z = 0.6f;
             e.setRoom (room);
             gss::GravityWell well;
             well.amount = 0.6f;
             e.setWell (well);
         }, true },
    };
    const int total = sr / 2;
    struct Out
    {
        std::vector<float> l, r;
        std::vector<std::vector<float>> sends;
        int grains = 0;
    };
    int differing = 0, compared = 0;
    double worstFours = 0.0, worstEight = 0.0, peak = 0.0;
    bool finite = true;
    for (std::size_t kind = 0; kind < kinds.size(); ++kind)
        for (int trial = 0; trial < 12; ++trial)
        {
            gss::GrainSettings s;
            s.shape = (trial % 6) * 0.1f;
            s.overlap = 1.0f + static_cast<float> (trial % 4) * 2.0f;
            s.startSec = 0.6;
            s.speed = (trial % 4) * 0.5;
            s.spraySec = 0.2;
            s.reverseProbability = (trial % 3) * 0.4f;
            s.octaveProbability = (trial % 2) * 0.5f;
            s.skewRandom = 0.5f;
            s.envelope = static_cast<gss::GrainEnvelope> (trial % 5);
            s.balanceRandom = 0.3f;
            const double rate = trial % 3 == 0 ? 1.0 : 1.0 / static_cast<double> (1 << (trial % 4));  // (1: whole samples at speed 1's grains)
            const bool half = trial % 2 == 1;
            gss::GrainSource src;
            if (half)
                src.ring16[0] = src.ring16[1] = ring16.data();
            else
                src.ring[0] = src.ring[1] = asFloat.data();
            src.mask = (trial % 4 == 3 ? 4096 : size) - 1;  // (a small ring: its end crossed often)
            src.rate = rate;
            src.validFrom = 0;
            src.readyEnd = std::int64_t (1) << 30;
            const int block = 64 + (trial * 53) % 400;
            const auto render = [&] (int path) {  // 0: the build's own, 1: the fours, 2: per sample
                gss::GrainEngine e;
                e.prepare (sr, 1);
                e.setFoursForTests (path == 1);
                e.setScalarForTests (path == 2);
                e.start (s, 7000 + static_cast<std::uint64_t> (kind) * 100 + static_cast<std::uint64_t> (trial), 1);
                kinds[kind].set (e);
                Out o;
                o.l.assign (static_cast<std::size_t> (total), 0.0f);
                o.r.assign (o.l.size(), 0.0f);
                o.sends.assign (static_cast<std::size_t> (2 * gss::room::numSends), std::vector<float> (o.l.size(), 0.0f));
                for (int at = 0; at < total; at += block)
                {
                    float* outs[2 * gss::room::numSends];
                    for (int k = 0; k < 2 * gss::room::numSends; ++k)
                        outs[k] = o.sends[static_cast<std::size_t> (k)].data() + at;
                    if (kinds[kind].room)
                        e.setSendOutputs (outs);
                    e.render (&src, o.l.data() + at, o.r.data() + at, std::min (block, total - at));
                }
                o.grains = e.activeGrains();
                return o;
            };
            const Out own = render (0), fours = render (1), slow = render (2);
            const auto bits = [] (const std::vector<float>& a, const std::vector<float>& b) {
                return std::memcmp (a.data(), b.data(), a.size() * sizeof (float)) != 0 ? 1 : 0;
            };
            const auto apart = [&] (const std::vector<float>& a, const std::vector<float>& b) {
                double worst = 0.0;
                for (std::size_t i = 0; i < a.size(); ++i)
                {
                    finite = finite && std::isfinite (a[i]) && std::isfinite (b[i]);
                    worst = std::max (worst, static_cast<double> (std::abs (a[i] - b[i])));
                    peak = std::max (peak, static_cast<double> (std::abs (a[i])));
                }
                return worst;
            };
            int now = bits (own.l, fours.l) + bits (own.r, fours.r);
            worstFours = std::max ({ worstFours, apart (fours.l, slow.l), apart (fours.r, slow.r) });
            worstEight = std::max ({ worstEight, apart (own.l, slow.l), apart (own.r, slow.r) });
            for (std::size_t k = 0; k < own.sends.size(); ++k)
            {
                now += bits (own.sends[k], fours.sends[k]);
                worstFours = std::max (worstFours, apart (fours.sends[k], slow.sends[k]));
                worstEight = std::max (worstEight, apart (own.sends[k], slow.sends[k]));
            }
            if (now != 0)
                std::printf ("  grains by fours: %s, trial %d: %d buffers differ from the build's own loop\n", kinds[kind].name, trial, now);
            differing += now;
            compared += 2 + static_cast<int> (own.sends.size());
            CHECK (own.grains == fours.grains && own.grains == slow.grains);
        }
    std::printf ("  grains by fours (%s): %d of %d buffers differ in any bit from the build's own loop; from the per-sample code within %.1e (the build's own: %.1e; peak %.1f)\n",
                 gss::GrainEngine::foursCompiled() ? "compiled" : "not in this build", differing, compared, worstFours, worstEight, peak);
    CHECK (finite && peak > 0.5);
    // The same bits as the build's own loop (the loop of eight where there is one; itself otherwise).
    CHECK (differing == 0);
    // And as near the per-sample code as the loop of eight is on this machine (ramps go by eights
    // there, by samples here: a moving grain's gains differ by a step's part).
    CHECK (worstFours < 0.1 * peak && worstFours <= worstEight * 1.001 + 1.0e-6);
}

// The grain engine's behaviour, against exact expectations where it has them.
void testGrainEngineBehaviour()
{
    const int sr = 48000;
    std::mt19937 rng (77);
    std::uniform_real_distribution<float> uni (-1.0f, 1.0f);
    std::vector<float> noise (1 << 18);
    for (float& v : noise)
        v = uni (rng);
    std::vector<float> ramp (1 << 18);
    for (std::size_t i = 0; i < ramp.size(); ++i)
        ramp[i] = static_cast<float> (i);

    // 1. The eight-wide path equals the per-sample one, over random settings and sources
    //    (rates down to 1/32, reverse, octaves, skew, programs, any block size).
    {
        double worst = 0.0;
        int mismatchedCounts = 0;
        for (int trial = 0; trial < 60; ++trial)
        {
            gss::GrainSettings s;
            s.shape = (trial % 7) * 0.1f;
            s.overlap = 1.0f + static_cast<float> (trial % 5);
            s.startSec = 2.0;
            s.speed = (trial % 4) * 0.5;
            s.spraySec = 0.3;
            s.reverseProbability = (trial % 3) * 0.4f;
            s.octaveProbability = (trial % 2) * 0.5f;
            s.skewRandom = 0.6f;
            s.envelope = static_cast<gss::GrainEnvelope> (trial % 5);
            s.volumeRandomDb = 3.0f;
            s.balanceRandom = 0.4f;
            const double rate = 1.0 / static_cast<double> (1 << (trial % 6));
            const gss::GrainSource src = ringSource (noise, static_cast<std::int64_t> (0.5 * sr * rate), static_cast<std::int64_t> (5.0 * sr * rate), rate);
            gss::GrainEngine fast, slow;
            fast.prepare (sr, 1);
            slow.prepare (sr, 1);
            slow.setScalarForTests (true);
            fast.start (s, 100 + static_cast<std::uint64_t> (trial), 1);
            slow.start (s, 100 + static_cast<std::uint64_t> (trial), 1);
            gss::GrainProgram program;
            program.offsetSec = 0.1 * (trial % 3);
            program.gain = 0.8f;
            fast.setProgram (0, program);
            slow.setProgram (0, program);
            std::vector<float> fl (static_cast<std::size_t> (sr), 0.0f), fr (fl.size(), 0.0f), sl (fl.size(), 0.0f), sR (fl.size(), 0.0f);
            const int block = 1 + (trial * 37) % 700;
            for (int done = 0; done < sr;)
            {
                const int n = std::min (block, sr - done);
                fast.render (&src, fl.data() + done, fr.data() + done, n);
                slow.render (&src, sl.data() + done, sR.data() + done, n);
                done += n;
                mismatchedCounts += fast.activeGrains() != slow.activeGrains();
            }
            for (std::size_t i = 0; i < fl.size(); ++i)
                worst = std::fmax (worst, std::fmax (std::abs (fl[i] - sl[i]), std::abs (fr[i] - sR[i])));
        }
        std::printf ("  grain paths: eight-wide vs per-sample within %.1e (signal up to about 3)\n", worst);
        CHECK (worst < 1e-4 && mismatchedCounts == 0);
    }

    // 1b. Half-precision rings (the layer streams' storage) read the same values as a float
    //     ring holding them, in both paths, also across a small ring's end (wrapping often).
    {
        const std::size_t size = 4096;
        std::vector<gss::dsp::half> ring16 (size + 16);
        std::vector<float> asFloat (size);
        for (std::size_t i = 0; i < size; ++i)
        {
            ring16[i] = gss::dsp::floatToHalf (noise[i]);
            asFloat[i] = gss::dsp::halfToFloat (ring16[i]);
        }
        for (std::size_t i = 0; i < 16; ++i)
            ring16[size + i] = ring16[i];  // the copy of the start
        double worst = 0.0;
        for (int trial = 0; trial < 40; ++trial)
        {
            gss::GrainSettings s;
            s.shape = (trial % 7) * 0.1f;
            s.overlap = 2.0f + static_cast<float> (trial % 3);
            s.startSec = 2.0;
            s.speed = (trial % 4) * 0.5;
            s.spraySec = 0.3;
            s.reverseProbability = (trial % 3) * 0.4f;
            s.octaveProbability = (trial % 2) * 0.5f;
            const double rate = 1.0 / static_cast<double> (1 << (trial % 6));
            gss::GrainSource half, plain;
            half.ring16[0] = half.ring16[1] = ring16.data();
            plain.ring[0] = plain.ring[1] = asFloat.data();
            for (gss::GrainSource* src : { &half, &plain })
            {
                src->mask = size - 1;
                src->rate = rate;
                src->validFrom = 0;
                src->readyEnd = std::int64_t (1) << 30;
            }
            gss::GrainEngine fast, slow, reference;
            fast.prepare (sr, 1);
            slow.prepare (sr, 1);
            reference.prepare (sr, 1);
            slow.setScalarForTests (true);
            reference.setScalarForTests (true);
            for (gss::GrainEngine* e : { &fast, &slow, &reference })
                e->start (s, 300 + static_cast<std::uint64_t> (trial), 1);
            std::vector<float> fl (static_cast<std::size_t> (sr / 2), 0.0f), fr (fl.size(), 0.0f), sl (fl.size(), 0.0f), sR (fl.size(), 0.0f),
                rl (fl.size(), 0.0f), rR (fl.size(), 0.0f);
            fast.render (&half, fl.data(), fr.data(), static_cast<int> (fl.size()));
            slow.render (&half, sl.data(), sR.data(), static_cast<int> (fl.size()));
            reference.render (&plain, rl.data(), rR.data(), static_cast<int> (fl.size()));
            for (std::size_t i = 0; i < fl.size(); ++i)
                worst = std::fmax (worst, std::fmax (std::fmax (std::abs (fl[i] - sl[i]), std::abs (fr[i] - sR[i])),
                                                     std::fmax (std::abs (sl[i] - rl[i]), std::abs (sR[i] - rR[i]))));
        }
        std::printf ("  half-precision rings: eight-wide, per-sample and float reads within %.1e\n", worst);
        CHECK (worst < 1e-5);
    }

    // 2. Block size does not matter (one source: identical grains), and the pool holds dense,
    //    short grains at any block size.
    {
        gss::GrainSettings s;
        s.overlap = 16.0f;
        s.lengthScale = 0.25f;
        s.startSec = 2.0;
        const gss::GrainSource src = ringSource (noise, 0, 1 << 18);
        auto run = [&] (int block) {
            gss::GrainEngine e;
            e.prepare (sr, 1);
            e.start (s, 5, 1);
            std::vector<float> l (static_cast<std::size_t> (sr), 0.0f), r (l.size(), 0.0f);
            for (int done = 0; done < sr; done += block)
                e.render (&src, l.data() + done, r.data() + done, std::min (block, sr - done));
            return l;
        };
        // The same grains whatever the block size (the eight-wide groups fall differently, so
        // only rounding may differ).
        const auto a = run (64), b = run (4096), c = run (7);
        double worst = 0.0;
        for (std::size_t i = 0; i < a.size(); ++i)
            worst = std::fmax (worst, std::fmax (std::abs (a[i] - b[i]), std::abs (a[i] - c[i])));
        CHECK (worst < 1e-4);
    }

    // 3. Density: on average `overlap` grains sound; gain programs scale exactly.
    for (float overlap : { 1.0f, 2.0f, 4.0f })
    {
        gss::GrainSettings s;
        s.overlap = overlap;
        s.startSec = 2.0;
        s.speed = 0.0;
        const gss::GrainSource src = ringSource (noise, 0, 1 << 18);
        gss::GrainEngine e;
        e.prepare (sr, 1);
        e.start (s, 9, 1);
        std::vector<float> l (64), r (64);
        double sum = 0.0;
        const int blocks = 20 * sr / 64;
        for (int b = 0; b < blocks; ++b)
        {
            e.render (&src, l.data(), r.data(), 64);
            sum += e.activeGrains();
        }
        const double mean = sum / blocks;
        std::printf ("  grains: overlap %.0f gives %.2f sounding on average\n", overlap, mean);
        CHECK (std::abs (mean / overlap - 1.0) < 0.1);
    }
    {
        gss::GrainSettings s;
        s.startSec = 2.0;
        const gss::GrainSource src = ringSource (noise, 0, 1 << 18);
        gss::GrainEngine a, b;
        a.prepare (sr, 1);
        b.prepare (sr, 1);
        a.start (s, 3, 1);
        b.start (s, 3, 1);
        gss::GrainProgram half;
        half.gain = 0.5f;
        b.setProgram (0, half);
        std::vector<float> al (4096, 0.0f), ar (4096, 0.0f), bl (4096, 0.0f), br (4096, 0.0f);
        a.render (&src, al.data(), ar.data(), 4096);
        b.render (&src, bl.data(), br.data(), 4096);
        bool exact = true;
        for (std::size_t i = 0; i < al.size(); ++i)
            exact = exact && bl[i] == 0.5f * al[i];
        CHECK (exact);
    }

    // 4. Isolated grains on a ramp (value = ring position): where they read, which way, how long.
    auto isolatedGrain = [&] (gss::GrainSettings s, const gss::GrainProgram& program, std::vector<float>& out) {
        s.overlap = 0.05f;
        s.lengthJitter = 0.0f;
        s.spraySec = 0.0;
        s.preroll = false;
        gss::GrainEngine e;
        e.prepare (sr, 1);
        e.start (s, 21, 1);
        e.setProgram (0, program);
        const gss::GrainSource src = ringSource (ramp, 0, 1 << 18);
        out.assign (static_cast<std::size_t> (sr), 0.0f);
        std::vector<float> r (out.size(), 0.0f);
        e.render (&src, out.data(), r.data(), static_cast<int> (out.size()));
        std::size_t first = 0;
        while (first < out.size() && out[first] == 0.0f)
            ++first;
        std::size_t last = first;
        while (last < out.size() && out[last] != 0.0f)
            ++last;
        return std::pair<std::size_t, std::size_t> { first, last };
    };
    {
        gss::GrainSettings s;
        s.startSec = 2.0;
        s.speed = 0.0;
        gss::GrainProgram offset;
        offset.offsetSec = 0.5;
        std::vector<float> out;
        const auto [first, last] = isolatedGrain (s, offset, out);
        const std::size_t middle = (first + last) / 2;
        // At the envelope's middle (gain 1 there) the ramp's value is the read position: the
        // playhead (start + offset) marks the grain's content centre.
        const double read = out[middle];
        std::printf ("  isolated grain: reads %.1f at its middle (playhead %.1f), %zu samples long\n", read, 2.5 * sr, last - first);
        CHECK (std::abs (read - 2.5 * sr) < 2.0);
        CHECK (std::abs (static_cast<double> (last - first) - 0.03 * sr) < 3.0);
        // Forwards the ramp rises through the grain; backwards it falls.
        const double rise = static_cast<double> (out[middle + 100]) - out[middle - 100];
        gss::GrainSettings back = s;
        back.reverseProbability = 1.0f;
        std::vector<float> rev;
        const auto [rf, rl] = isolatedGrain (back, offset, rev);
        const std::size_t rm = (rf + rl) / 2;
        const double fall = static_cast<double> (rev[rm + 100]) - rev[rm - 100];
        CHECK (rise > 0.0 && fall < 0.0);
        // Length scale x2: twice as long.
        gss::GrainSettings longer = s;
        longer.lengthScale = 2.0f;
        std::vector<float> lo;
        const auto [lf, ll] = isolatedGrain (longer, offset, lo);
        CHECK (std::abs (static_cast<double> (ll - lf) - 0.06 * sr) < 3.0);
        // An octave-up grain also centres on the playhead (it reads twice the span).
        gss::GrainSettings octave = s;
        octave.octaveProbability = 1.0f;
        std::vector<float> oc;
        for (std::uint64_t seed = 0; seed < 8; ++seed)
        {
            const auto [of, ol] = isolatedGrain (octave, offset, oc);
            CHECK (std::abs (oc[(of + ol) / 2] - 2.5 * sr) < 2.0);
        }
    }

    // 5. A ring poisoned with NaN outside its valid range: grains never read there, whatever
    //    the direction, octave, rate, guard or spray.
    {
        std::vector<float> poisoned (1 << 16);
        bool finite = true;
        for (int trial = 0; trial < 40; ++trial)
        {
            const double rate = 1.0 / static_cast<double> (1 << (trial % 5));
            const auto from = static_cast<std::int64_t> (1000 + 37 * trial), to = from + 20000;
            for (std::size_t i = 0; i < poisoned.size(); ++i)
            {
                const auto p = static_cast<std::int64_t> (i);
                poisoned[i] = (p >= from && p < to) ? uni (rng) : std::numeric_limits<float>::quiet_NaN();
            }
            gss::GrainSource src = ringSource (poisoned, from, to, rate);
            src.guard = trial % 3 == 0 ? 0 : 512;
            gss::GrainSettings s;
            s.shape = (trial % 4) * 0.15f;
            s.startSec = (trial % 2 == 0 ? 0.2 : 4.0) / rate * from / sr * rate;
            s.speed = (trial % 3) - 1.0;
            s.spraySec = 2.0;
            s.reverseProbability = 0.5f;
            s.octaveProbability = 0.5f;
            gss::GrainEngine e;
            e.prepare (sr, 1);
            e.start (s, 1000 + static_cast<std::uint64_t> (trial), 1);
            e.setScalarForTests (trial % 2 == 1);
            std::vector<float> l (static_cast<std::size_t> (sr / 2), 0.0f), r (l.size(), 0.0f);
            e.render (&src, l.data(), r.data(), static_cast<int> (l.size()));
            for (std::size_t i = 0; i < l.size(); ++i)
                finite = finite && std::isfinite (l[i]) && std::isfinite (r[i]);
        }
        CHECK (finite);
    }

    // 5a. Once the ring wraps, grains keep the guard clear of its oldest kept sample (here NaN
    //     below it, though validFrom is lower), whatever the speed.
    {
        std::vector<float> ring (1 << 17);
        const std::int64_t wrapFrom = 60000, guard = 512;
        for (std::size_t i = 0; i < ring.size(); ++i)
            ring[i] = static_cast<std::int64_t> (i) <= wrapFrom + guard ? std::numeric_limits<float>::quiet_NaN() : uni (rng);
        bool finite = true;
        for (int trial = 0; trial < 12; ++trial)
        {
            gss::GrainSource src = ringSource (ring, 0, 1 << 17);
            src.wrapFrom = wrapFrom;
            src.guard = guard;
            gss::GrainSettings s;
            s.shape = (trial % 3) * 0.2f;
            s.speed = trial % 2;
            s.startSec = 70000.0 / sr;
            s.spraySec = 0.5;
            s.reverseProbability = 0.5f;
            gss::GrainEngine e;
            e.prepare (sr, 1);
            e.start (s, 50 + static_cast<std::uint64_t> (trial), 1);
            std::vector<float> l (static_cast<std::size_t> (sr / 4), 0.0f), r (l.size(), 0.0f);
            e.render (&src, l.data(), r.data(), static_cast<int> (l.size()));
            for (std::size_t i = 0; i < l.size(); ++i)
                finite = finite && std::isfinite (l[i]) && std::isfinite (r[i]);
        }
        CHECK (finite);
    }

    // 5b. Skewed asymmetric envelopes keep the smooth shape's power (energy of one grain on an
    //     all-ones source).
    {
        std::vector<float> ones (1 << 18, 1.0f);
        auto grainEnergy = [&] (gss::GrainEnvelope shape, float skew) {
            gss::GrainSettings s;
            s.overlap = 0.05f;
            s.lengthJitter = 0.0f;
            s.envelope = shape;
            s.skew = skew;
            s.startSec = 1.0;
            s.preroll = false;
            gss::GrainEngine e;
            e.prepare (sr, 1);
            e.start (s, 4, 1);
            const gss::GrainSource src = ringSource (ones, 0, 1 << 18);
            std::vector<float> l (static_cast<std::size_t> (sr), 0.0f), r (l.size(), 0.0f);
            e.render (&src, l.data(), r.data(), static_cast<int> (l.size()));
            std::size_t first = 0;
            while (first < l.size() && l[first] == 0.0f)
                ++first;
            double energy = 0.0;
            for (std::size_t i = first; i < l.size() && l[i] != 0.0f; ++i)
                energy += static_cast<double> (l[i]) * l[i];
            return energy;
        };
        const double reference = grainEnergy (gss::GrainEnvelope::smooth, 0.0f);
        double worst = 0.0;
        for (auto shape : { gss::GrainEnvelope::percussive, gss::GrainEnvelope::reversed, gss::GrainEnvelope::trapezoid })
            for (float skew : { -1.0f, 0.0f, 1.0f })
                worst = std::fmax (worst, std::abs (10.0 * std::log10 (grainEnergy (shape, skew) / reference)));
        std::printf ("  skewed envelopes: grain energy within %.3f dB of the smooth one\n", worst);
        CHECK (worst < 0.1);
    }

    // 6. Pre-roll: the note starts with the cloud already full.
    {
        std::vector<float> ones (1 << 18, 1.0f);
        const gss::GrainSource src = ringSource (ones, 0, 1 << 18);
        // Averaged over many notes (one note's grains are too few to say).
        auto levels = [&] (bool preroll) {
            double head = 0.0, body = 0.0;
            for (std::uint64_t seed = 0; seed < 400; ++seed)
            {
                gss::GrainSettings s;
                s.startSec = 2.0;
                s.preroll = preroll;
                s.overlap = 4.0f;
                gss::GrainEngine e;
                e.prepare (sr, 1);
                e.start (s, seed, 1);
                std::vector<float> l (static_cast<std::size_t> (sr / 2), 0.0f), r (l.size(), 0.0f);
                e.render (&src, l.data(), r.data(), static_cast<int> (l.size()));
                for (std::size_t i = 0; i < 480; ++i)  // the first 10 ms
                    head += l[i];
                for (std::size_t i = 12000; i < l.size(); ++i)
                    body += l[i];
            }
            return (head / 480.0) / (body / static_cast<double> (sr / 2 - 12000));
        };
        const double with = levels (true), without = levels (false);
        std::printf ("  grains in the first 10 ms: %.2f of the steady level with pre-roll, %.2f without\n", with, without);
        CHECK (with > 0.85 && with < 1.15 && without < 0.4);
    }
}

// Sub-band streams: every shape's layout fits the rings prepared (sample rates 44.1..96 k),
// bands a stream does not render are empty sources, the smallest ring equals a huge one over
// many wraps (also from a negative start frame and after a restart), and two full-size bands
// whose weights add up to one add up to the full-band stream (DC and Nyquist bins included).
void testLayerStreamBandModes()
{
    for (int sr : { 44100, 48000, 88200, 96000 })
    {
        const auto x = sine (440.0, sr, sr, 0.2f);
        const gss::SlotAsset asset = stereoAsset (x, x, sr);
        gss::LayerStream stream;
        stream.prepare (asset, 0, 1 << 15, gss::timeBandSemitones (0.6f));
        int failed = 0;
        gss::TimeBandLayout layout;
        for (int i = 0; i <= 1200; ++i)
        {
            layout.build (sr, asset.fftSize, gss::timeBandSemitones (0.0005f * static_cast<float> (i)));
            const bool ok = stream.start (gss::LayerStreamSettings {}, 0, &layout);
            failed += ! ok || stream.numBands() != static_cast<int> (layout.bands.size());
        }
        CHECK (failed == 0);
        CHECK (stream.grainSource (stream.numBands()).ring16[0] == nullptr && stream.grainSource (-1).ring16[0] == nullptr
               && stream.grainSource (-1).ring[0] == nullptr);
    }

    const int sr = 44100;
    std::vector<float> left, right;
    arpeggioSignal (sr, 8.0, left, right);
    const gss::SlotAsset asset = stereoAsset (left, right, sr);
    gss::TimeBandLayout bands;
    bands.build (sr, asset.fftSize, gss::timeBandSemitones (0.5f));
    gss::LayerStreamSettings s;
    s.steps = 2;
    gss::LayerStream small, large;
    small.prepare (asset, 3, 1, gss::timeBandSemitones (0.6f));
    large.prepare (asset, 3, 1 << 20, gss::timeBandSemitones (0.6f));
    int mismatches = 0;
    auto compare = [&] (int frames) {
        for (int f = 0; f < frames; ++f)
        {
            small.renderFrame();
            large.renderFrame();
            for (int b = 0; b < small.numBands(); ++b)
            {
                const gss::GrainSource a = small.grainSource (b), c = large.grainSource (b);
                const auto down = static_cast<std::int64_t> (std::lround (1.0 / a.rate));
                const std::int64_t hop = asset.hop / down;
                for (std::int64_t q = a.readyEnd - hop; q < a.readyEnd; ++q)
                    for (int ch = 0; ch < 2; ++ch)
                        mismatches += ringSample (a, ch, q) != ringSample (c, ch, q);
            }
        }
    };
    CHECK (small.start (s, -3, &bands) && large.start (s, -3, &bands));
    compare (150);  // well past the source's end too
    CHECK (small.start (s, 40, &bands) && large.start (s, 40, &bands));
    compare (30);
    CHECK (mismatches == 0);

    // Two full-size bands with amplitude weights 1 on complementary bins add up to the full
    // band (the band synthesis' DC and Nyquist handling).
    gss::TimeBandLayout halves;
    halves.bandSemitones = 60.0f;
    const int split = 300, numBins = asset.numBins;
    halves.bands.push_back ({ 0, split, asset.fftSize, 0, 0, 0.0f });
    halves.bands.push_back ({ split, numBins, asset.fftSize, static_cast<std::size_t> (split), 1, 0.0f });
    halves.weights.assign (static_cast<std::size_t> (numBins), 1.0f);
    gss::LayerStream banded, whole;
    banded.prepare (asset, 1, 1 << 15, 1.0f);
    whole.prepare (asset, 1, 1 << 15);
    CHECK (banded.start (s, 5, &halves));
    whole.start (s, 5);
    for (int f = 0; f < 30; ++f)
    {
        banded.renderFrame();
        whole.renderFrame();
    }
    const gss::GrainSource b0 = banded.grainSource (0), b1 = banded.grainSource (1), w = whole.grainSource();
    double worst = 0.0, peak = 0.0;
    for (std::int64_t q = w.validFrom; q < w.readyEnd; ++q)
        for (int ch = 0; ch < 2; ++ch)
        {
            const float sum = ringSample (b0, ch, q) + ringSample (b1, ch, q);
            const float ref = ringSample (w, ch, q);
            worst = std::fmax (worst, std::abs (sum - ref));
            peak = std::fmax (peak, std::abs (ref));
        }
    std::printf ("  two complementary full-size bands vs the full band: within %.1e of the peak\n", worst / peak);
    CHECK (worst < 2e-3 * peak);  // each ring rounds to half precision on its own

    // A band's weights land on the right bins (DC and Nyquist included): a full-size band with
    // weights 1 / 0.5 in alternate groups of four bins equals the full band of the same source
    // with its magnitudes scaled so (unmoved streams are linear in the magnitudes).
    {
        std::mt19937 rng (17);
        std::normal_distribution<float> gauss (0.0f, 0.2f);
        std::vector<float> nl (static_cast<std::size_t> (4 * sr)), nr (nl.size());
        for (std::size_t i = 0; i < nl.size(); ++i)
        {
            nl[i] = gauss (rng);
            nr[i] = gauss (rng);
        }
        const gss::SlotAsset noise = stereoAsset (nl, nr, sr);
        const int nb = noise.numBins;
        std::vector<float> byBin (static_cast<std::size_t> (nb));
        for (int k = 0; k < nb; ++k)
            byBin[static_cast<std::size_t> (k)] = (k / 4) % 2 == 0 || k == nb - 1 ? 1.0f : 0.5f;
        gss::SlotAsset scaled = noise;
        for (std::size_t i = 0; i < scaled.magnitude.size(); ++i)
            scaled.magnitude[i] = gss::dsp::floatToHalf (gss::dsp::halfToFloat (scaled.magnitude[i]) * byBin[i % static_cast<std::size_t> (nb)]);
        gss::TimeBandLayout weighted;
        weighted.bandSemitones = 60.0f;
        weighted.bands.push_back ({ 0, nb, noise.fftSize, 0, 0, 0.0f });
        weighted.bands.push_back ({ 0, 4, 32, static_cast<std::size_t> (nb), 1, 0.0f });  // a second, silent band
        weighted.weights = byBin;
        weighted.weights.insert (weighted.weights.end(), 4, 0.0f);
        gss::LayerStreamSettings still;
        still.snapStrength = 0.0f;
        gss::LayerStream bandStream, plain;
        bandStream.prepare (noise, 2, 1 << 15, 1.0f);
        plain.prepare (scaled, 2, 1 << 15);
        CHECK (bandStream.start (still, 5, &weighted));
        plain.start (still, 5);
        for (int f = 0; f < 20; ++f)
        {
            bandStream.renderFrame();
            plain.renderFrame();
        }
        const gss::GrainSource a = bandStream.grainSource (0), b = plain.grainSource();
        double apart = 0.0, top = 0.0;
        for (std::int64_t q = b.validFrom; q < b.readyEnd; ++q)
            for (int ch = 0; ch < 2; ++ch)
            {
                apart = std::fmax (apart, std::abs (static_cast<double> (ringSample (a, ch, q))
                                                    - ringSample (b, ch, q)));
                top = std::fmax (top, std::abs (static_cast<double> (ringSample (b, ch, q))));
            }
        std::printf ("  band weights: a weighted full-size band vs the weighted source, within %.1e of the peak\n", apart / top);
        CHECK (apart < 1e-5 * top);

    }
}
// The test signal of tests/golden/make_transient_golden.py, sample for sample: three steady
// partials, a 660 Hz pluck at 1.25 s, four noise hits (louder on the left), a little noise.
std::vector<float> transientTestSignal (int channel)
{
    const int sr = 44100, length = 110250;
    const double pi = 3.141592653589793, hits[] = { 0.4, 0.9, 1.6, 2.1 };
    std::vector<float> out (static_cast<std::size_t> (length));
    std::uint32_t state = static_cast<std::uint32_t> (channel + 1);
    for (int i = 0; i < length; ++i)
    {
        state = 1664525u * state + 1013904223u;
        const double noise = state / 4294967296.0 * 2.0 - 1.0;
        const double t = static_cast<double> (i) / sr;
        double x = 0.15 * std::sin (2.0 * pi * 220.0 * t) + 0.08 * std::sin (2.0 * pi * 330.0 * t + 0.3 * channel)
                 + 0.05 * std::sin (2.0 * pi * 440.0 * t) + 0.003 * noise;
        if (t >= 1.25)
            x += 0.3 * std::sin (2.0 * pi * 660.0 * (t - 1.25)) * std::exp (-(t - 1.25) / 0.15);
        for (double hit : hits)
            if (t >= hit)
                x += (channel == 0 ? 0.7 : 0.5) * noise * std::exp (-(t - hit) / 0.012);
        out[static_cast<std::size_t> (i)] = static_cast<float> (x);
    }
    return out;
}

// The edge test signal of tests/golden/make_transient_golden.py (mono, 1 s): a hit on the very
// first sample, 70 Hz and 330 Hz from the start, a second hit 50 ms before the end.
std::vector<float> edgeTestSignal()
{
    const int sr = 44100, length = 44100;
    const double pi = 3.141592653589793;
    std::vector<float> out (static_cast<std::size_t> (length));
    std::uint32_t state = 7;
    for (int i = 0; i < length; ++i)
    {
        state = 1664525u * state + 1013904223u;
        const double noise = state / 4294967296.0 * 2.0 - 1.0;
        const double t = static_cast<double> (i) / sr;
        double x = 0.2 * std::sin (2.0 * pi * 70.0 * t) + 0.1 * std::sin (2.0 * pi * 330.0 * t) + 0.002 * noise
                 + 0.6 * noise * std::exp (-t / 0.015);
        if (t >= 0.95)
            x += 0.5 * noise * std::exp (-(t - 0.95) / 0.01);
        out[static_cast<std::size_t> (i)] = static_cast<float> (x);
    }
    return out;
}

// Compares a transient part with a prototype table (per 256-sample block and channel: energy,
// dot product with the input): blocks within 40 dB of the loudest within 0.05 dB and aligned,
// the others no louder than that. Returns the prototype's total transient energy.
double compareWithPrototype (const char* file, const char* label, const float* const* input, const std::vector<float>* parts,
                             int numChannels, int length)
{
    std::ifstream in (std::string (GSS_TEST_DATA_DIR) + "/" + file);
    CHECK (in.good());
    int block = 0, c = 0, rows = 0;
    double energy = 0.0, dot = 0.0;
    std::vector<double> refEnergy, gotEnergy, refDot, gotDot;
    while (in >> block >> c >> energy >> dot)
    {
        double e = 0.0, d = 0.0;
        if (c < numChannels && (block + 1) * 256 <= length)
            for (int i = block * 256; i < (block + 1) * 256; ++i)
            {
                const double t = parts[c][static_cast<std::size_t> (i)];
                e += t * t;
                d += t * input[c][i];
            }
        refEnergy.push_back (energy);
        gotEnergy.push_back (e);
        refDot.push_back (dot);
        gotDot.push_back (d);
        ++rows;
    }
    CHECK (rows == numChannels * (length / 256));
    if (rows == 0)
        return 0.0;
    const double top = *std::max_element (refEnergy.begin(), refEnergy.end());
    double worstDb = 0.0, worstDot = 0.0, refTotal = 0.0, gotTotal = 0.0;
    int loud = 0;
    bool quiet = true;
    for (std::size_t i = 0; i < refEnergy.size(); ++i)
    {
        refTotal += refEnergy[i];
        gotTotal += gotEnergy[i];
        if (refEnergy[i] > 1e-4 * top)
        {
            ++loud;
            worstDb = std::max (worstDb, std::abs (10.0 * std::log10 (gotEnergy[i] / refEnergy[i])));
            worstDot = std::max (worstDot, std::abs (gotDot[i] - refDot[i]) / std::sqrt (refEnergy[i] * top));
        }
        else
            quiet = quiet && gotEnergy[i] < 2e-4 * top;
    }
    std::printf ("  transient split vs the prototype (%s): %d blocks within 40 dB of the loudest, worst %.4f dB, dot within %.1e;"
                 " total %.4f dB\n", label, loud, worstDb, worstDot, 10.0 * std::log10 (gotTotal / refTotal));
    CHECK (quiet);
    CHECK (loud >= 10);
    CHECK (worstDb < 0.05);
    CHECK (worstDot < 1e-3);
    CHECK (std::abs (10.0 * std::log10 (gotTotal / refTotal)) < 0.01);
    return refTotal;
}

// The transient split against the prototype (stereo; mono with attacks at both ends and low
// frequencies), independent of the thread count, for any length; steady tones stay out of it,
// as do clicks under the floor; the asset keeps it as float16 PCM and analyses the rest.
void testTransientSplit()
{
    const auto left = transientTestSignal (0), right = transientTestSignal (1);
    const int length = static_cast<int> (left.size());
    const float* input[2] = { left.data(), right.data() };
    std::vector<float> parts[2] = { std::vector<float> (left.size()), std::vector<float> (left.size()) };
    float* out[2] = { parts[0].data(), parts[1].data() };
    gss::splitTransients (input, 2, length, out, 3);
    const double refTotal = compareWithPrototype ("transient_blocks.txt", "stereo", input, parts, 2, length);
    {
        const auto edges = edgeTestSignal();
        const float* edgeIn[1] = { edges.data() };
        std::vector<float> edgeParts[1] = { std::vector<float> (edges.size()) };
        float* edgeOut[1] = { edgeParts[0].data() };
        gss::splitTransients (edgeIn, 1, static_cast<int> (edges.size()), edgeOut, 2);
        compareWithPrototype ("transient_edges.txt", "mono, attacks at both ends", edgeIn, edgeParts, 1, static_cast<int> (edges.size()));
    }

    CHECK (refTotal > 0.0);
    // Any thread count gives the same samples (0 counts as 1).
    for (int threads : { 0, 1, 2, 7 })
    {
        std::vector<float> again[2] = { std::vector<float> (left.size()), std::vector<float> (left.size()) };
        float* to[2] = { again[0].data(), again[1].data() };
        gss::splitTransients (input, 2, length, to, threads);
        CHECK (again[0] == parts[0] && again[1] == parts[1]);
    }
    // Very short inputs (fewer frames than the medians are long, more threads than frames):
    // finite, the same for any thread count, nothing written past the end.
    for (int count : { 1, 511, 513, 2047 })
    {
        std::vector<float> one (static_cast<std::size_t> (count) + 1, 7.0f), eight (one);
        float* toOne[1] = { one.data() };
        float* toEight[1] = { eight.data() };
        gss::splitTransients (input, 1, count, toOne, 1);
        gss::splitTransients (input, 1, count, toEight, 8);
        CHECK (one == eight && one.back() == 7.0f);
        CHECK (std::all_of (one.begin(), one.end() - 1, [] (float x) { return std::isfinite (x) && std::abs (x) < 2.0f; }));
    }
    // A click 70 dB under a loud tone (its cells under the 100 dB floor) is left alone; the same
    // click with the tone 40 dB quieter is a transient.
    for (float toneLevel : { 0.9f, 0.009f })
    {
        const int sr = 44100;
        auto x = sine (440.0, sr, sr, toneLevel);
        std::fill (x.begin() + sr / 2, x.end(), 0.0f);
        x[static_cast<std::size_t> (sr * 3 / 4)] = 3e-4f;
        const float* clickIn[1] = { x.data() };
        std::vector<float> t (x.size());
        float* clickOut[1] = { t.data() };
        gss::splitTransients (clickIn, 1, sr, clickOut, 2);
        double around = 0.0;
        for (int i = sr * 3 / 4 - 2048; i < sr * 3 / 4 + 2048; ++i)
            around += static_cast<double> (t[static_cast<std::size_t> (i)]) * t[static_cast<std::size_t> (i)];
        const double click = 3e-4 * 3e-4;
        std::printf ("  transient split: a click with the tone at %.2f: %.3f of its energy transient\n", toneLevel, around / click);
        CHECK (toneLevel > 0.5f ? around < 0.01 * click : around > 0.3 * click);
    }

    // Steady tones: nothing is transient between their sudden start and their cut-off end (both
    // clicks, as in the prototype).
    {
        const int sr = 44100;
        const auto tone = mix (sine (220.0, sr, 2 * sr, 0.3f), sine (1375.0, sr, 2 * sr, 0.1f));
        const float* toneIn[1] = { tone.data() };
        std::vector<float> t (tone.size());
        float* toneOut[1] = { t.data() };
        gss::splitTransients (toneIn, 1, 2 * sr, toneOut, 4);
        double inE = 0.0, edgeE = 0.0, middleE = 0.0;
        for (std::size_t i = 0; i < tone.size(); ++i)
        {
            const double e = static_cast<double> (t[i]) * t[i];
            inE += static_cast<double> (tone[i]) * tone[i];
            (i < static_cast<std::size_t> (sr / 10) || i >= tone.size() - static_cast<std::size_t> (sr / 5) ? edgeE : middleE) += e;
        }
        std::printf ("  transient split: steady tones keep %.1f dB in the transient part (start and end %.1f dB)\n",
                     10.0 * std::log10 (middleE / inE + 1e-30), 10.0 * std::log10 (edgeE / inE + 1e-30));
        CHECK (middleE < 1e-8 * inE);
        CHECK (edgeE < 1e-3 * inE);
    }

    // The asset: transient PCM as float16, the STFT of the rest.
    {
        const int sr = 44100;
        gss::AssetBuildOptions options = engineOptions();
        options.splitTransients = true;
        const gss::SlotAsset asset = gss::buildSlotAsset (input, 2, length, sr, gss::Key { 9, gss::Mode::major }, options);
        CHECK (gss::validateSlotAsset (asset).empty());
        CHECK (asset.numSamples == length);
        CHECK (asset.transient.size() == 2 * asset.transientStride() && asset.transientStride() == left.size() + 48);
        double worst = 0.0;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < length; ++i)
                worst = std::max (worst, static_cast<double> (std::abs (gss::dsp::halfToFloat (asset.transientChannel (ch)[i])
                                                                        - parts[ch][static_cast<std::size_t> (i)])));
        CHECK (worst < 1e-3);
        const gss::SlotAsset whole = gss::buildSlotAsset (input, 2, length, sr, gss::Key { 9, gss::Mode::major }, engineOptions());
        gss::SlotAsset withoutPcm = asset;
        withoutPcm.transient.clear();
        CHECK (whole.transient.empty() && asset.bytes() == withoutPcm.bytes() + 2 * asset.transientStride() * sizeof (gss::dsp::half));
        gss::SlotAsset noisyPad = asset;  // the padding must stay silent
        noisyPad.transient[3] = gss::dsp::floatToHalf (0.5f);
        CHECK (gss::validateSlotAsset (noisyPad) == "transient padding");
        noisyPad = asset;
        noisyPad.transient[noisyPad.transientStride() + gss::SlotAsset::transientLead + static_cast<std::size_t> (length) + 31] = gss::dsp::floatToHalf (0.5f);
        CHECK (gss::validateSlotAsset (noisyPad) == "transient padding");
        // The transient spectrum counts both channels: the same transients on the left only or
        // on the right only give the same one.
        {
            const std::vector<float> silence (left.size(), 0.0f);
            const float* onLeft[2] = { left.data(), silence.data() };
            const float* onRight[2] = { silence.data(), left.data() };
            const gss::SlotAsset l = gss::buildSlotAsset (onLeft, 2, length, sr, gss::Key { 9, gss::Mode::major }, options);
            const gss::SlotAsset r = gss::buildSlotAsset (onRight, 2, length, sr, gss::Key { 9, gss::Mode::major }, options);
            double total = 0.0;
            for (float v : l.transientSpectrum)
                total += v;
            CHECK (total > 0.0 && l.transientSpectrum == r.transientSpectrum);
        }
        // In the frame of the second hit the rest has much less high-frequency energy than the input.
        const int m = static_cast<int> (std::lround (0.9 * sr / asset.hop));
        double restHigh = 0.0, wholeHigh = 0.0;
        for (int ch = 0; ch < 2; ++ch)
            for (int b = asset.numBins / 4; b < asset.numBins; ++b)
            {
                double totalRest = 0.0, totalWhole = 0.0;
                for (int j = 0; j < asset.numLayers; ++j)
                {
                    totalRest += static_cast<double> (asset.W[static_cast<std::size_t> (b * asset.numLayers + j)]) * asset.H[static_cast<std::size_t> (j * asset.numFrames + m)];
                    totalWhole += static_cast<double> (whole.W[static_cast<std::size_t> (b * whole.numLayers + j)]) * whole.H[static_cast<std::size_t> (j * whole.numFrames + m)];
                }
                restHigh += std::pow (gss::dsp::halfToFloat (asset.magnitudeFrame (ch, m)[b]) * totalRest, 2.0);
                wholeHigh += std::pow (gss::dsp::halfToFloat (whole.magnitudeFrame (ch, m)[b]) * totalWhole, 2.0);
            }
        std::printf ("  asset with transients apart: %.1f MB of PCM; the hit's frame above 5.5 kHz %.1f dB against the whole input\n",
                     asset.transient.size() * 2.0 / 1e6, 10.0 * std::log10 (restHigh / wholeHigh));
        CHECK (restHigh < 0.1 * wholeHigh);
    }

    // Bad options and input.
    {
        bool threw = false;
        gss::TransientOptions bad;
        bad.kernel = 16;
        try { gss::splitTransients (input, 2, length, out, 2, bad); }
        catch (const std::invalid_argument&) { threw = true; }
        CHECK (threw);
        threw = false;
        std::vector<float> broken (left);
        broken[1000] = std::numeric_limits<float>::quiet_NaN();
        const float* brokenIn[1] = { broken.data() };
        try { gss::splitTransients (brokenIn, 1, length, out, 2); }
        catch (const std::invalid_argument&) { threw = true; }
        CHECK (threw);
        threw = false;
        try { gss::buildSlotAsset (brokenIn, 1, length, 44100, gss::Key {}); }
        catch (const std::invalid_argument&) { threw = true; }
        CHECK (threw);
    }
}

// parallelFor: every index once, worker numbers in range, an exception from any part reaches
// the caller after all parts have finished.
void testParallelFor()
{
    for (int threads : { 1, 3, 8 })
    {
        std::vector<int> seen (100, 0);
        std::atomic<int> badWorker { 0 };
        gss::parallelFor (100, threads, [&] (int begin, int end, int worker) {
            if (worker < 0 || worker >= threads)
                ++badWorker;
            for (int i = begin; i < end; ++i)
                ++seen[static_cast<std::size_t> (i)];
        });
        CHECK (std::all_of (seen.begin(), seen.end(), [] (int n) { return n == 1; }) && badWorker == 0);
        std::atomic<int> finished { 0 };
        bool caught = false;
        try
        {
            gss::parallelFor (100, threads, [&] (int begin, int, int) {
                if (begin >= 50 || threads == 1)
                    throw std::runtime_error ("part");
                ++finished;
            });
        }
        catch (const std::runtime_error&) { caught = true; }
        CHECK (caught);
        CHECK (threads == 1 || finished == (threads + 1) / 2);
    }
    gss::parallelFor (0, 4, [] (int begin, int end, int) { CHECK (begin == 0 && end == 0); });
}

double logCentroid (const std::vector<float>& W, int bins, int layers, int j, double binHz)
{
    double num = 0.0, den = 0.0;
    for (int b = 1; b < bins; ++b)
        if (b * binHz >= 50.0)
        {
            const double w = W[static_cast<std::size_t> (b * layers + j)];
            num += std::log (b * binHz) * w;
            den += w;
        }
    return num / den;
}

// KL-NMF: recovers known templates from their mixture (sorted dark to bright), the divergence
// never rises, the result does not depend on the thread count; in the asset the layers add up
// to the source.
void testNmf()
{
    const int bins = 300, frames = 410, k = 3;
    const double binHz = 10.0;
    const double centres[k] = { 200.0, 40.0, 120.0 };  // not in centroid order
    std::vector<double> w0 (static_cast<std::size_t> (bins * k)), h0 (static_cast<std::size_t> (k * frames));
    for (int j = 0; j < k; ++j)
    {
        double sum = 0.0;
        for (int b = 0; b < bins; ++b)
            sum += w0[static_cast<std::size_t> (b * k + j)] = std::exp (-0.5 * std::pow ((b - centres[j]) / 9.0, 2.0)) + 1e-3;
        for (int b = 0; b < bins; ++b)
            w0[static_cast<std::size_t> (b * k + j)] /= sum;
    }
    std::mt19937 rng (11);
    std::uniform_real_distribution<double> uni (0.0, 1.0);
    for (auto& h : h0)
        h = 2.0 * std::pow (uni (rng), 3.0) + 0.01;
    std::vector<float> V (static_cast<std::size_t> (frames * bins));
    for (int m = 0; m < frames; ++m)
        for (int b = 0; b < bins; ++b)
        {
            double v = 0.0;
            for (int j = 0; j < k; ++j)
                v += w0[static_cast<std::size_t> (b * k + j)] * h0[static_cast<std::size_t> (j * frames + m)];
            V[static_cast<std::size_t> (m * bins + b)] = static_cast<float> (v);
        }
    const gss::NmfResult fit = gss::factorise (V.data(), frames, bins, k, 300, binHz, 5, 4, true);
    CHECK (fit.W.size() == static_cast<std::size_t> (bins * k) && fit.H.size() == static_cast<std::size_t> (k * frames));
    CHECK (fit.divergence.size() == 300);
    bool falling = true;
    for (std::size_t i = 1; i < fit.divergence.size(); ++i)
        falling = falling && fit.divergence[i] <= fit.divergence[i - 1] * (1.0 + 1e-6) + 1e-12;
    double total = 0.0;
    for (float v : V)
        total += v;
    CHECK (falling);
    CHECK (fit.divergence.back() < 1e-3 * total);
    // Matching templates in centroid order: 40, 120, 200.
    const int expected[k] = { 1, 2, 0 };
    double worstMatch = 1.0, worstSum = 0.0;
    bool finite = true, sorted = true;
    for (int j = 0; j < k; ++j)
    {
        double dotp = 0.0, a2 = 0.0, b2 = 0.0, sum = 0.0;
        for (int b = 0; b < bins; ++b)
        {
            const double a = fit.W[static_cast<std::size_t> (b * k + j)], e = w0[static_cast<std::size_t> (b * k + expected[j])];
            finite = finite && std::isfinite (a) && a >= 0.0;
            dotp += a * e;
            a2 += a * a;
            b2 += e * e;
            sum += a;
        }
        worstMatch = std::min (worstMatch, dotp / std::sqrt (a2 * b2));
        worstSum = std::max (worstSum, std::abs (sum - 1.0));
        if (j > 0)
            sorted = sorted && logCentroid (fit.W, bins, k, j - 1, binHz) < logCentroid (fit.W, bins, k, j, binHz);
    }
    std::printf ("  NMF of a known mixture: divergence %.2e of the total after 300 iterations, never rising;"
                 " templates match within %.4f (cosine)\n", fit.divergence.back() / total, worstMatch);
    CHECK (finite && sorted);
    CHECK (worstMatch > 0.99);
    CHECK (worstSum < 1e-4);
    for (int threads : { 1, 2, 5 })
    {
        const gss::NmfResult again = gss::factorise (V.data(), frames, bins, k, 300, binHz, 5, threads, false);
        CHECK (again.W == fit.W && again.H == fit.H && again.divergence.empty());
    }
    bool threw = false;
    try { gss::factorise (V.data(), frames, bins, 17, 10, binHz, 5, 2); }
    catch (const std::invalid_argument&) { threw = true; }
    CHECK (threw);

    // Centroids leave out bins under 50 Hz: a template with a big 30 Hz bump and the rest at
    // 2.5 kHz sorts after one at 1 kHz (with 30 Hz counted it would sort first).
    {
        const int bins2 = 300, frames2 = 200;
        std::vector<double> t0 (static_cast<std::size_t> (bins2)), t1 (t0.size()), h2 (static_cast<std::size_t> (2 * frames2));
        for (int b = 0; b < bins2; ++b)
        {
            t0[static_cast<std::size_t> (b)] = 4.0 * std::exp (-0.5 * std::pow (b - 3.0, 2.0)) + std::exp (-0.5 * std::pow ((b - 250.0) / 5.0, 2.0)) + 1e-3;
            t1[static_cast<std::size_t> (b)] = std::exp (-0.5 * std::pow ((b - 100.0) / 5.0, 2.0)) + 1e-3;
        }
        for (auto& h : h2)
            h = uni (rng) + 0.05;
        std::vector<float> V2 (static_cast<std::size_t> (frames2 * bins2));
        for (int m = 0; m < frames2; ++m)
            for (int b = 0; b < bins2; ++b)
                V2[static_cast<std::size_t> (m * bins2 + b)] = static_cast<float> (t0[static_cast<std::size_t> (b)] * h2[static_cast<std::size_t> (m)]
                                                                                    + t1[static_cast<std::size_t> (b)] * h2[static_cast<std::size_t> (frames2 + m)]);
        const gss::NmfResult two = gss::factorise (V2.data(), frames2, bins2, 2, 200, binHz, 3, 2);
        CHECK (two.W[100 * 2 + 0] > two.W[3 * 2 + 0] && two.W[3 * 2 + 1] > two.W[100 * 2 + 1]);
    }

    // In the asset: magnitude x sum_k W H gives back the source magnitude (the stand-in's
    // product is the reference), and the templates go dark to bright.
    {
        const int sr = 44100;
        const auto left = transientTestSignal (0), right = transientTestSignal (1);
        const float* input[2] = { left.data(), right.data() };
        const int length = static_cast<int> (left.size());
        gss::AssetBuildOptions options = engineOptions();
        options.realNmf = true;
        options.nmfIterations = 60;
        gss::AssetBuildTimes times;
        const gss::SlotAsset real = gss::buildSlotAsset (input, 2, length, sr, gss::Key { 9, gss::Mode::major }, options, &times);
        const gss::SlotAsset quick = gss::buildSlotAsset (input, 2, length, sr, gss::Key { 9, gss::Mode::major }, engineOptions());
        CHECK (gss::validateSlotAsset (real).empty());
        const int layers = real.numLayers;
        // Also: the model sum W H fits the linked magnitude sqrt (L^2 + R^2) (as a whole).
        double worst = 0.0, peak = 0.0, misfit = 0.0, linkedSum = 0.0;
        std::vector<float> folded;
        int clamped = 0;
        for (int m = 0; m < real.numFrames; ++m)
            for (int b = 0; b < real.numBins; ++b)
            {
                double a = 0.0, q = 0.0, linked = 0.0;
                for (int j = 0; j < layers; ++j)
                {
                    a += static_cast<double> (real.W[static_cast<std::size_t> (b * layers + j)]) * real.H[static_cast<std::size_t> (j * real.numFrames + m)];
                    q += static_cast<double> (quick.W[static_cast<std::size_t> (b * layers + j)]) * quick.H[static_cast<std::size_t> (j * quick.numFrames + m)];
                }
                for (int ch = 0; ch < 2; ++ch)
                {
                    const double source = gss::dsp::halfToFloat (quick.magnitudeFrame (ch, m)[b]) * q;
                    const double back = gss::dsp::halfToFloat (real.magnitudeFrame (ch, m)[b]) * a;
                    peak = std::max (peak, source);
                    if (source > 1e-3)
                    {
                        worst = std::max (worst, std::abs (back - source) / source);
                        folded.push_back (gss::dsp::halfToFloat (real.magnitudeFrame (ch, m)[b]));
                    }
                    clamped += gss::dsp::halfToFloat (real.magnitudeFrame (ch, m)[b]) >= 65504.0f ? 1 : 0;
                    linked += source * source;
                }
                linked = std::sqrt (linked);
                misfit += std::abs (a - linked);
                linkedSum += linked;
            }
        std::printf ("  asset with the real NMF: the model misses the linked magnitude by %.3f of its sum\n", misfit / linkedSum);
        CHECK (misfit < 0.12 * linkedSum);
        // The stored magnitude is the source over the model: about 1 where there is sound, never
        // clipped at the float16 maximum.
        std::nth_element (folded.begin(), folded.begin() + static_cast<std::ptrdiff_t> (folded.size() / 2), folded.end());
        const float medianFolded = folded[folded.size() / 2];
        std::printf ("  asset with the real NMF: stored magnitude / source median %.3f, %d cells at the float16 maximum\n", medianFolded, clamped);
        CHECK (medianFolded > 0.5f && medianFolded < 2.0f);
        CHECK (clamped == 0);
        bool ordered = true;
        for (int j = 1; j < layers; ++j)
            ordered = ordered && logCentroid (real.W, real.numBins, layers, j - 1, static_cast<double> (sr) / real.fftSize)
                                 <= logCentroid (real.W, real.numBins, layers, j, static_cast<double> (sr) / real.fftSize);
        std::printf ("  asset with the real NMF: layers add up to the source within %.1e (peak %.1f); %.2f s (NMF %.2f s)\n",
                     worst, peak, times.total, times.nmf);
        CHECK (worst < 2e-3);
        CHECK (ordered);
        CHECK (times.nmf > 0.0 && times.total >= times.nmf);

        // The whole asset (transients apart, real NMF) is the same with 1 and 4 threads.
        gss::AssetBuildOptions full;
        full.nmfIterations = 30;
        full.threads = 1;
        const gss::SlotAsset single = gss::buildSlotAsset (input, 2, length, sr, gss::Key { 9, gss::Mode::major }, full);
        full.threads = 4;
        const gss::SlotAsset four = gss::buildSlotAsset (input, 2, length, sr, gss::Key { 9, gss::Mode::major }, full);
        CHECK (gss::validateSlotAsset (four).empty());
        CHECK (single.magnitude == four.magnitude && single.phase == four.phase && single.pitchedShare == four.pitchedShare);
        CHECK (single.W == four.W && single.H == four.H && single.transient == four.transient && ! four.transient.empty());
        CHECK (single.regionLo == four.regionLo && single.regionCorrection == four.regionCorrection && single.regionPrev == four.regionPrev);
        gss::SlotAsset shorter = quick;  // no transient PCM, whose size would give it away first
        shorter.numSamples -= quick.hop;
        CHECK (gss::validateSlotAsset (quick).empty() && gss::validateSlotAsset (shorter) == "sample count");
    }
}

} // namespace

// The arpeggio (snapped, so moved regions carry phase history) over stereo noise (an unpitched
// share for the owning voice).
gss::SlotAsset arpeggioNoiseAsset (int sr, double seconds)
{
    std::vector<float> left, right;
    arpeggioSignal (sr, seconds, left, right);
    std::mt19937 rng (5);
    std::normal_distribution<float> gauss (0.0f, 0.05f);
    for (std::size_t i = 0; i < left.size(); ++i)
    {
        left[i] += gauss (rng);
        right[i] += gauss (rng);
    }
    return stereoAsset (left, right, sr);
}

// The shared layout table gives the layouts a voice would build for itself.
void testTimeBandLayoutTable()
{
    const int sr = 48000, n = 8192;
    gss::TimeBandLayoutTable table;
    table.build (sr, n, gss::timeBandSemitones (0.6f));
    CHECK (table.size() == gss::bandSemitonesGridIndex (gss::timeBandSemitones (0.6f)) + 1);
    int mismatches = 0;
    for (int i = 0; i <= 600; ++i)
    {
        const float shape = 0.001f * static_cast<float> (i);
        gss::TimeBandLayout own;
        own.build (sr, n, gss::timeBandSemitones (shape));
        const gss::TimeBandLayout& shared = table.forShape (shape);
        bool same = own.bands.size() == shared.bands.size() && own.weights == shared.weights && own.bandSemitones == shared.bandSemitones;
        for (std::size_t b = 0; same && b < own.bands.size(); ++b)
            same = own.bands[b].lo == shared.bands[b].lo && own.bands[b].hi == shared.bands[b].hi
                && own.bands[b].fftSize == shared.bands[b].fftSize && own.bands[b].weightOffset == shared.bands[b].weightOffset
                && own.bands[b].index == shared.bands[b].index;
        mismatches += same ? 0 : 1;
    }
    std::printf ("  layout table: %d layouts (%.1f MB), %d of 601 shapes differ from a layout of their own\n", table.size(),
                 static_cast<double> (table.bytes()) / 1048576.0, mismatches);
    CHECK (mismatches == 0);
    CHECK (table.forShape (0.0f).bands.size() == 1);
    CHECK (&table.forShape (0.9f) == &table.at (table.size() - 1));  // narrower than the table: its narrowest
    const gss::TimeBandLayoutTable none;
    CHECK (none.forShape (0.4f).bands.empty());
    // A stream refuses a table for another sample rate or FFT size.
    const gss::SlotAsset asset = arpeggioAsset (44100, 1.0);
    gss::TimeBandLayoutTable otherSize;
    otherSize.build (44100, n / 2, gss::timeBandSemitones (0.6f));
    for (const gss::TimeBandLayoutTable* t : { &table, &otherSize })
    {
        gss::LayerStream stream;
        bool threw = false;
        try
        {
            stream.prepare (asset, 0, 1 << 15, *t);
        }
        catch (const std::invalid_argument&)
        {
            threw = true;
        }
        CHECK (threw);
    }
}

// Every ring sample a grain may read (all bands, both channels) with the valid ranges.
std::vector<double> readableRings (const gss::LayerStream& s)
{
    std::vector<double> out;
    for (int b = 0; b < s.numBands(); ++b)
    {
        const gss::GrainSource g = s.grainSource (b);
        out.push_back (static_cast<double> (g.validFrom));
        out.push_back (static_cast<double> (g.readyEnd));
        for (std::int64_t q = g.validFrom; q < g.readyEnd; ++q)
            for (int c = 0; c < 2; ++c)
                out.push_back (ringSample (g, c, q));
    }
    return out;
}

double worstDifference (const std::vector<double>& a, const std::vector<double>& b, double& peak)
{
    peak = 0.0;
    if (a.size() != b.size())
        return std::numeric_limits<double>::infinity();
    double worst = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        worst = std::fmax (worst, std::abs (a[i] - b[i]));
        peak = std::fmax (peak, std::abs (a[i]));
    }
    return worst;
}

// The start-window cache's mechanism: a stream restored from a captured window continues
// exactly as the stream that rendered it (full band and sub-bands, across ring wraps); the
// voice that owns the unpitched share adds it from a window of its own; windows that do not fit
// are refused.
void testStartWindow()
{
    const int sr = 44100;
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 6.0);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    struct Run
    {
        const gss::TimeBandLayout* layout;
        int first;  // 14: the window wraps the rings; -3: it starts before the asset
    };
    const gss::TimeBandLayout* bands = &layouts.forShape (0.4f);
    for (const Run run : { Run { nullptr, 14 }, Run { bands, 14 }, Run { nullptr, -3 }, Run { bands, 20 } })
    {
        const gss::TimeBandLayout* layout = run.layout;
        gss::LayerStreamSettings pitched;
        pitched.steps = 2;
        pitched.snapStrength = 0.7f;
        pitched.withStatic = false;
        gss::LayerStream a, b;
        a.prepare (asset, 1, 1 << 15, layouts);
        b.prepare (asset, 1, 1 << 15, layouts);
        // b played something else before: stale rings and phase history.
        gss::LayerStreamSettings other;
        other.steps = -3;
        b.start (other, 40, layout);
        for (int f = 0; f < 12; ++f)
            b.renderFrame();
        a.start (pitched, run.first, layout);
        for (int f = 0; f < 9; ++f)
            a.renderFrame();
        gss::StartWindow window;
        a.capture (window);
        bool wraps = false;  // does a span cross its ring's end?
        for (std::size_t sb = 0; sb < window.spans.size(); ++sb)
        {
            const auto down = layout != nullptr ? static_cast<std::int64_t> (asset.fftSize / layout->bands[sb].fftSize) : 1;
            const auto capacity = static_cast<std::int64_t> (window.ringCapacity) / down;
            const auto at = ((window.spans[sb].from % capacity) + capacity) % capacity;
            wraps = wraps || at + static_cast<std::int64_t> (window.spans[sb].count) > capacity;
        }
        CHECK (b.restore (window));
        {
            // Straight after the restore, each ring's copy of its start matches it.
            bool restoredCopies = true;
            for (int band = 0; band < b.numBands(); ++band)
            {
                const gss::GrainSource g = b.grainSource (band);
                for (int c = 0; c < 2; ++c)
                    for (std::size_t i = 0; i < 16; ++i)
                        restoredCopies = restoredCopies && g.ring16[c][g.mask + 1 + i] == g.ring16[c][i];
            }
            CHECK (restoredCopies);
        }
        bool same = true;
        for (int round = 0; round < 2; ++round)
        {
            // 3 frames (the restored samples and partial sums still readable), then 30 more
            // (the ring has wrapped: only the phase history carries over).
            for (int f = 0; f < (round == 0 ? 3 : 30); ++f)
            {
                a.renderFrame();
                b.renderFrame();
            }
            same = same && readableRings (a) == readableRings (b);
        }
        std::printf ("  start window (%s, from frame %d%s): restored stream %s the one that rendered it, window %.0f kB\n",
                     layout == nullptr ? "full band" : "8 sub-bands", run.first, wraps ? ", across the ring's end" : "",
                     same ? "matches" : "DIFFERS FROM", static_cast<double> (window.bytes()) / 1024.0);
        CHECK (same);
        CHECK (wraps || run.first != 14);
        // Each ring's copy of its start (grains read pairs across the end) is current, also
        // after a restore.
        bool copies = true;
        for (const gss::LayerStream* st : { &a, &b })
            for (int band = 0; band < st->numBands(); ++band)
            {
                const gss::GrainSource g = st->grainSource (band);
                for (int c = 0; c < 2; ++c)
                    for (std::size_t i = 0; i < 16; ++i)
                        copies = copies && g.ring16[c][g.mask + 1 + i] == g.ring16[c][i];
            }
        CHECK (copies);

        // The owner: the pitched window plus the unpitched share's own window.
        gss::LayerStreamSettings owner = pitched, unpitched = pitched;
        owner.withStatic = true;
        unpitched.withPitched = false;
        unpitched.withStatic = true;
        gss::LayerStream o, alone, r;
        o.prepare (asset, 1, 1 << 15, layouts);
        alone.prepare (asset, 1, 1 << 15, layouts);
        r.prepare (asset, 1, 1 << 15, layouts);
        o.start (owner, run.first, layout);
        alone.start (unpitched, run.first, layout);
        for (int f = 0; f < 9; ++f)
        {
            o.renderFrame();
            alone.renderFrame();
        }
        gss::StartWindow staticWindow, ownerWindow;  // same frames: one has the unpitched share already
        alone.capture (staticWindow);
        o.capture (ownerWindow);
        CHECK (r.restore (window, &staticWindow) && r.currentSettings().withStatic);
        double worst = 0.0, peak = 0.0;
        for (int round = 0; round < 2; ++round)
        {
            for (int f = 0; f < (round == 0 ? 3 : 30); ++f)
            {
                o.renderFrame();
                r.renderFrame();
            }
            double p = 0.0;
            worst = std::fmax (worst, worstDifference (readableRings (o), readableRings (r), p));
            peak = std::fmax (peak, p);
        }
        std::printf ("  start window (%s), owner: pitched + unpitched windows within %.1e of the peak\n",
                     layout == nullptr ? "full band" : "8 sub-bands", worst / peak);
        CHECK (worst < 1e-5 * peak);

        // Refused: another ring size or layer, a static part with the pitched share or of
        // other frames, a layout a stream without sub-band rings cannot hold.
        gss::LayerStream larger, otherLayer, plain;
        larger.prepare (asset, 1, 1 << 16, layouts);
        otherLayer.prepare (asset, 2, 1 << 15, layouts);
        plain.prepare (asset, 1, 1 << 15);
        CHECK (! larger.restore (window));
        CHECK (! otherLayer.restore (window));
        CHECK (! r.restore (window, &window));
        alone.renderFrame();
        gss::StartWindow later;
        alone.capture (later);
        CHECK (! r.restore (window, &later));
        CHECK (plain.restore (window) == (layout == nullptr));
        // A static part for a window that has the unpitched share already, or of another layer;
        // a damaged window (its spans do not match the rings): refused, and the stream still
        // plays after a start().
        gss::StartWindow otherStatic, damaged = window;
        CHECK (! r.restore (ownerWindow, &staticWindow));
        gss::LayerStream otherAlone;
        otherAlone.prepare (asset, 2, 1 << 15, layouts);
        otherAlone.start (unpitched, run.first, layout);
        for (int f = 0; f < 9; ++f)
            otherAlone.renderFrame();
        otherAlone.capture (otherStatic);
        CHECK (! r.restore (window, &otherStatic));
        damaged.spans[0].count -= 1;
        CHECK (! b.restore (damaged));
        b.start (pitched, run.first, layout);
        for (int f = 0; f < 6; ++f)
            b.renderFrame();
        CHECK (b.readyEnd() > b.validFrom());
    }
}

// A stream restarted with another layout sounds as if it had started with it fresh (no band
// spectrum of the old layout left behind).
void testLayerStreamLayoutSwitch()
{
    const int sr = 44100;
    std::mt19937 rng (19);
    std::normal_distribution<float> gauss (0.0f, 0.2f);
    std::vector<float> nl (static_cast<std::size_t> (4 * sr)), nr (nl.size());
    for (std::size_t i = 0; i < nl.size(); ++i)
    {
        nl[i] = gauss (rng);
        nr[i] = gauss (rng);
    }
    const gss::SlotAsset noise = stereoAsset (nl, nr, sr);
    gss::LayerStreamSettings still;
    still.snapStrength = 0.0f;
    // A stream restarted with another layout sounds as if it had started with it fresh.
    gss::TimeBandLayoutTable table;
    table.build (sr, noise.fftSize, gss::timeBandSemitones (0.6f));
    gss::LayerStream reused, fresh;
    reused.prepare (noise, 1, 1 << 15, table);
    fresh.prepare (noise, 1, 1 << 15, table);
    reused.start (still, 8, &table.forShape (0.5f));
    for (int f = 0; f < 12; ++f)
        reused.renderFrame();
    reused.start (still, 8, &table.forShape (0.3f));
    fresh.start (still, 8, &table.forShape (0.3f));
    for (int f = 0; f < 12; ++f)
    {
        reused.renderFrame();
        fresh.renderFrame();
    }
    CHECK (readableRings (reused) == readableRings (fresh));
}

// Output of a voice over `seconds`, in blocks of `block` (left then right).
std::vector<float> playVoice (gss::TimeVoice& voice, int sr, double seconds, int block)
{
    const auto total = static_cast<std::size_t> (seconds * sr);
    std::vector<float> l (total, 0.0f), r (total, 0.0f);
    for (std::size_t done = 0; done < total;)
    {
        const int count = static_cast<int> (std::min<std::size_t> (static_cast<std::size_t> (block), total - done));
        voice.render (l.data() + done, r.data() + done, count);
        done += static_cast<std::size_t> (count);
    }
    l.insert (l.end(), r.begin(), r.end());
    return l;
}

// Note-on fill: a voice whose streams start where TimeVoice puts them and render only as far
// as the grains read sounds exactly like one whose streams start well before and run well
// ahead (larger rings, so nothing is overwritten): no grain is moved for want of source. Across
// shapes, sprays, speeds (a frozen playhead keeps every grain near the start), octave and
// reversed grains, and per-layer programs.
void testTimeVoiceFill()
{
    const int sr = 48000;
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 6.0);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    struct Case
    {
        const char* name;
        gss::GrainSettings grains;
        bool programs;
    };
    gss::GrainSettings base;
    base.startSec = 2.5;
    Case cases[6] = { { "shape 0", base, false }, { "frozen", base, false }, { "frozen, spray 0.4, shape 0.4", base, false },
                      { "speed 2, octaves, reverse, length x2", base, false }, { "shape 0.5, speed 0.5, layer programs", base, true },
                      { "start of the sample, shape 0.2", base, false } };
    cases[5].grains.startSec = 0.05;
    cases[5].grains.shape = 0.2f;
    cases[1].grains.speed = 0.0;
    cases[2].grains.speed = 0.0;
    cases[2].grains.spraySec = 0.4;
    cases[2].grains.shape = 0.4f;
    cases[3].grains.speed = 2.0;
    cases[3].grains.octaveProbability = 0.4f;
    cases[3].grains.reverseProbability = 0.5f;
    cases[3].grains.lengthScale = 2.0f;
    cases[4].grains.shape = 0.5f;
    cases[4].grains.speed = 0.5;
    std::vector<gss::GrainProgram> programs (static_cast<std::size_t> (asset.numLayers));
    for (int k = 0; k < asset.numLayers; ++k)
    {
        programs[static_cast<std::size_t> (k)].offsetSec = 0.12 * (k - 2.5);
        programs[static_cast<std::size_t> (k)].speedScale = 0.5 + 0.2 * k;
        programs[static_cast<std::size_t> (k)].sprayScale = 0.5 + 0.3 * k;
    }
    // Unmoved streams carry no phase history, so an earlier start changes nothing but the range.
    gss::LayerStreamSettings still;
    still.snapStrength = 0.0f;
    for (const Case& c : cases)
    {
        gss::TimeVoice exact, early, late;
        exact.prepare (asset, 1 << 16, &layouts);
        early.prepare (asset, 1 << 18, &layouts);
        late.prepare (asset, 1 << 16, &layouts);
        const gss::GrainProgram* p = c.programs ? programs.data() : nullptr;
        exact.start (c.grains, still, 11, p);
        early.start (c.grains, still, 11, p);
        late.start (c.grains, still, 11, p);
        int frames = 0;
        for (int k = 0; k < asset.numLayers; ++k)
        {
            early.stream (k).start (still, early.firstFrame (k) - 4, early.layout());
            late.stream (k).start (still, late.firstFrame (k) + 2, late.layout());
            frames += exact.framesToFill (k, 256);
        }
        const auto a = playVoice (exact, sr, 1.5, 256);
        std::vector<float> b (a.size(), 0.0f);
        const std::size_t half = a.size() / 2;
        for (std::size_t done = 0; done < half; done += 256)
        {
            for (int k = 0; k < asset.numLayers; ++k)
                early.fill (k, 256 + 8192);  // ahead of what the next block reads
            early.render (b.data() + done, b.data() + half + done, static_cast<int> (std::min<std::size_t> (256, half - done)));
        }
        playVoice (late, sr, 0.5, 256);
        double worst = 0.0, peak = 0.0;
        for (std::size_t i = 0; i < a.size(); ++i)
        {
            worst = std::fmax (worst, std::abs (static_cast<double> (a[i]) - b[i]));
            peak = std::fmax (peak, std::abs (static_cast<double> (a[i])));
        }
        std::printf ("  note-on fill (%s): %d bands, %.1f frames per layer; %d grains displaced (two frames later: %d); "
                     "differs from an earlier, further start by %.1e\n",
                     c.name, exact.numBands(), frames / static_cast<double> (asset.numLayers), exact.grains().displacedGrains(),
                     late.grains().displacedGrains(), worst);
        CHECK (worst == 0.0 && peak > 0.01);
        CHECK (exact.grains().displacedGrains() == 0 && early.grains().displacedGrains() == 0);
        if (c.grains.speed == 0.0)  // a frozen playhead keeps grains at the start: there it must show
            CHECK (late.grains().displacedGrains() > 0);
    }

    // A layout the rings were not sized for (the table rebuilt narrower after prepare): the
    // voice falls back to the full band and still plays every grain.
    gss::TimeBandLayoutTable changing;
    changing.build (sr, asset.fftSize, gss::timeBandSemitones (0.3f));
    gss::TimeVoice voice;
    voice.prepare (asset, 1 << 16, &changing);
    changing.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    gss::GrainSettings narrow = base;
    narrow.shape = 0.6f;
    voice.start (narrow, still, 3);
    const auto out = playVoice (voice, sr, 0.5, 256);
    double peak = 0.0;
    for (float v : out)
        peak = std::fmax (peak, std::abs (static_cast<double> (v)));
    CHECK (voice.numBands() == 1 && voice.layout() == nullptr && peak > 0.01 && voice.grains().displacedGrains() == 0);
}

// Once a ring wraps, grains keep clear of the samples being overwritten: a voice on a small
// ring sounds exactly like one on a large ring that reports the small one (same bounds, but
// nothing overwritten), while grains do press against the bound (some are moved). Fast scans,
// wide spray, full band and sub-bands, with and without the frame ahead.
void testTimeVoiceWrapGuard()
{
    const int sr = 48000;
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 6.0);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    gss::LayerStreamSettings still;
    still.snapStrength = 0.0f;
    struct Case
    {
        float shape;
        double speed;
        bool ahead;
    };
    for (const Case c : { Case { 0.0f, 3.0, true }, Case { 0.0f, 3.0, false }, Case { 0.3f, 3.0, true }, Case { 0.3f, 3.0, false },
                          Case { 0.0f, 6.0, true } })  // fast enough that a piece moves the ring more than a hop
        {
            const float shape = c.shape;
            const bool ahead = c.ahead;
            gss::GrainSettings g;
            g.shape = shape;
            g.startSec = 0.3;
            g.speed = c.speed;
            g.spraySec = 0.22;
            gss::TimeVoice small, large;
            small.prepare (asset, 1 << 15, &layouts);
            large.prepare (asset, 1 << 18, &layouts);
            large.setReportedRingForTests (1 << 15);
            small.setRenderAhead (ahead);
            large.setRenderAhead (ahead);
            small.setSprayFittingForTests (false);  // let grains press against the bound
            large.setSprayFittingForTests (false);
            small.start (g, still, 21);
            large.start (g, still, 21);
            const bool same = playVoice (small, sr, 0.8, 256) == playVoice (large, sr, 0.8, 256);
            std::printf ("  wrap guard (shape %.1f, speed %.0f%s): small ring %s the large one, %d grains held off the bound\n", shape,
                         c.speed, ahead ? ", frame ahead" : "", same ? "matches" : "DIFFERS FROM", small.grains().displacedGrains());
            CHECK (same && small.grains().displacedGrains() > 0);
        }
}

// A spray wider than the rings hold is narrowed at note-on, so no grain has to be moved to
// the ring's edge; rings sized for the spray limit hold it at every grain shape.
void testTimeVoiceSprayFit()
{
    const int sr = 48000;
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 6.0);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    const int ring = gss::TimeVoice::ringSamplesFor (sr, asset.fftSize, asset.hop, 0.4);
    gss::LayerStreamSettings still;
    still.snapStrength = 0.0f;
    bool fullAtLimit = true;
    for (float shape : { 0.0f, 0.3f, 0.6f })
    {
        gss::GrainSettings g;
        g.shape = shape;
        g.startSec = 2.5;
        g.spraySec = 0.4;
        gss::TimeVoice sized, small;
        sized.prepare (asset, ring, &layouts);
        small.prepare (asset, 1 << 15, &layouts);
        sized.start (g, still, 3);
        small.start (g, still, 3);
        playVoice (sized, sr, 1.0, 256);
        playVoice (small, sr, 1.0, 256);
        std::printf ("  spray fit (shape %.1f): ring %d keeps +-%.2f s, a 32768 ring narrows it to +-%.2f s; %d / %d grains moved\n", shape, ring,
                     sized.layerSpray (0), small.layerSpray (0), sized.grains().displacedGrains(), small.grains().displacedGrains());
        fullAtLimit = fullAtLimit && ! sized.sprayNarrowed() && sized.layerSpray (0) == 0.4 && sized.grains().displacedGrains() == 0;
        // (Unless even no spray fits: then the grains move inside, the last resort.)
        CHECK (small.sprayNarrowed() && small.layerSpray (0) < 0.4 && (! small.windowFits() || small.grains().displacedGrains() == 0));
    }
    CHECK (fullAtLimit);
    // Extreme grains (x4 long) on the sized ring: narrowed, still nothing moved.
    gss::GrainSettings g;
    g.shape = 0.5f;
    g.startSec = 2.5;
    g.spraySec = 0.4;
    g.lengthScale = 4.0f;
    gss::TimeVoice voice;
    voice.prepare (asset, ring, &layouts);
    voice.start (g, still, 4);
    playVoice (voice, sr, 1.0, 256);
    CHECK (voice.sprayNarrowed() && voice.grains().displacedGrains() == 0);

    // Per layer: a layer with a wide spray scale is narrowed, one with a small one keeps it;
    // and the narrowing goes no further than needed (the same voice with a slightly wider
    // spray than it was given does move grains).
    std::vector<gss::GrainProgram> programs (static_cast<std::size_t> (asset.numLayers));
    for (int k = 0; k < asset.numLayers; ++k)
        programs[static_cast<std::size_t> (k)].sprayScale = k == 0 ? 0.25 : 2.0;
    gss::GrainSettings wide;
    wide.shape = 0.0f;
    wide.startSec = 2.5;
    wide.spraySec = 0.3;
    gss::TimeVoice layered;
    layered.prepare (asset, 1 << 15, &layouts);
    layered.start (wide, still, 5, programs.data());
    playVoice (layered, sr, 1.0, 256);
    std::printf ("  spray fit per layer: layer 0 (scale 0.25) keeps +-%.3f s, layer 1 (scale 2) gets +-%.3f s of +-0.600, %d grains moved\n",
                 layered.layerSpray (0), layered.layerSpray (1), layered.grains().displacedGrains());
    CHECK (layered.layerSpray (0) == 0.3 * 0.25 && layered.layerSpray (1) < 0.6 && layered.layerSpray (1) > 0.0
           && layered.grains().displacedGrains() == 0);
    // Not far wider than that (fitting off): grains do move (the window it budgets is a little
    // wider than what grains reach in practice: the lead frames, the extremes of the spray).
    for (auto& p : programs)
        p.sprayScale = 1.0;
    gss::GrainSettings justOver = wide;
    justOver.spraySec = layered.layerSpray (1) + 0.1;
    gss::TimeVoice over;
    over.prepare (asset, 1 << 15, &layouts);
    over.setSprayFittingForTests (false);
    over.start (justOver, still, 5, programs.data());
    playVoice (over, sr, 2.0, 256);
    CHECK (over.grains().displacedGrains() > 0);
}

// Start-window cache in a voice: continuing every layer from windows rendered for an earlier
// note (another seed) sounds exactly like rendering the start; the voice that owns the
// unpitched share adds it from separate windows (equal up to rounding); windows for other
// steps, shapes or an earlier start are refused, and a refused layer plays as if started
// normally.
void testTimeVoiceStartFrom()
{
    const int sr = 48000, block = 256;
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 6.0);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    const int layers = asset.numLayers;
    gss::GrainSettings g;
    g.shape = 0.3f;
    g.startSec = 2.0;
    g.spraySec = 0.2;
    gss::LayerStreamSettings pitched;
    pitched.steps = 3;
    pitched.snapStrength = 0.8f;
    pitched.withStatic = false;
    gss::LayerStreamSettings unpitched = pitched, owner = pitched;
    unpitched.withPitched = false;
    unpitched.withStatic = true;
    owner.withStatic = true;

    // The cache: windows a builder voice rendered for these settings.
    std::vector<gss::StartWindow> windows (static_cast<std::size_t> (layers)), statics (windows.size());
    gss::TimeVoice builder;
    builder.prepare (asset, 1 << 16, &layouts);
    builder.start (g, pitched, 99);
    for (int k = 0; k < layers; ++k)
    {
        builder.fill (k, block);
        builder.stream (k).capture (windows[static_cast<std::size_t> (k)]);
    }
    builder.start (g, unpitched, 99);
    for (int k = 0; k < layers; ++k)
    {
        builder.fill (k, block);
        builder.stream (k).capture (statics[static_cast<std::size_t> (k)]);
    }

    gss::TimeVoice cached, plain;
    cached.prepare (asset, 1 << 16, &layouts);
    plain.prepare (asset, 1 << 16, &layouts);
    cached.start (g, pitched, 5);
    plain.start (g, pitched, 5);
    bool all = true;
    for (int k = 0; k < layers; ++k)
        all = cached.startFrom (k, windows[static_cast<std::size_t> (k)]) && all;
    CHECK (all);
    const bool same = playVoice (cached, sr, 1.0, block) == playVoice (plain, sr, 1.0, block);
    CHECK (same);

    cached.start (g, owner, 6);
    plain.start (g, owner, 6);
    CHECK (! cached.startFrom (0, windows[0]));  // the owner needs the unpitched share too
    all = true;
    for (int k = 0; k < layers; ++k)
        all = cached.startFrom (k, windows[static_cast<std::size_t> (k)], &statics[static_cast<std::size_t> (k)]) && all;
    CHECK (all);
    const auto a = playVoice (cached, sr, 1.0, block), b = playVoice (plain, sr, 1.0, block);
    double worst = 0.0, peak = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        worst = std::fmax (worst, std::abs (static_cast<double> (a[i]) - b[i]));
        peak = std::fmax (peak, std::abs (static_cast<double> (b[i])));
    }
    std::printf ("  start-window cache: voice %s; owner within %.1e of the peak\n", same ? "identical" : "DIFFERS", worst / peak);
    CHECK (worst < 2e-3 * peak);  // the two windows round to half precision apart

    // Refused: other steps, a wider spray (needs an earlier start), another shape (layout).
    gss::LayerStreamSettings otherSteps = pitched;
    otherSteps.steps = 4;
    cached.start (g, otherSteps, 5);
    CHECK (! cached.startFrom (0, windows[0]));
    gss::GrainSettings wider = g, otherShape = g, narrower = g;
    wider.spraySec = 0.4;
    otherShape.shape = 0.5f;
    narrower.spraySec = 0.1;
    cached.start (wider, pitched, 5);
    CHECK (! cached.startFrom (0, windows[0]));
    cached.start (otherShape, pitched, 5);
    CHECK (! cached.startFrom (0, windows[0]));
    cached.start (narrower, pitched, 5);
    CHECK (cached.startFrom (0, windows[0]));  // starts earlier than needed: still a hit
    gss::LayerStreamSettings otherStrength = pitched;
    otherStrength.snapStrength = 0.5f;
    cached.start (g, otherStrength, 5);
    CHECK (! cached.startFrom (0, windows[0]));
    cached.start (g, unpitched, 5);  // a voice rendering the unpitched share alone
    CHECK (! cached.startFrom (0, windows[0], &statics[0]));
    gss::GrainSettings later = g;  // a note far from where the windows were rendered
    later.startSec = 3.5;
    cached.start (later, pitched, 5);
    CHECK (! cached.startFrom (0, windows[0]));
    for (int k = 0; k < layers; ++k)
    {
        // A window with the unpitched share is not a pitched window.
        cached.start (g, pitched, 5);
        CHECK (! cached.startFrom (k, statics[static_cast<std::size_t> (k)]));
    }
    // A voice without the unpitched share ignores a static part it is given.
    cached.start (g, pitched, 8);
    plain.start (g, pitched, 8);
    for (int k = 0; k < layers; ++k)
        cached.startFrom (k, windows[static_cast<std::size_t> (k)], &statics[static_cast<std::size_t> (k)]);
    CHECK (playVoice (cached, sr, 0.5, block) == playVoice (plain, sr, 0.5, block));
    // A window the stream itself refuses (another layer's) leaves the layer started normally.
    cached.start (g, pitched, 7);
    plain.start (g, pitched, 7);
    CHECK (! cached.startFrom (0, windows[1]));
    for (int k = 1; k < layers; ++k)
        cached.startFrom (k, windows[static_cast<std::size_t> (k)]);
    CHECK (playVoice (cached, sr, 1.0, block) == playVoice (plain, sr, 1.0, block));
}

// A new snap strength for frames a stream has rendered already (2026-11-13, ARCHITECTURE 13.15):
// renderAgainFrom takes the stream back to a frame, and the frames from there are rendered over
// what the ring holds, each taking its own share of it out (the window's, as overlap-add put it
// in) as it adds itself. So:
// - what the ring offers stays as long (readyEnd, validFrom), every sample of it sound;
// - before the first frame rendered again and past the last one, the ring holds what it held, to
//   the bit;
// - behind the frames rendered again (from where all four frames over a sample are new), it
//   holds what a stream started at that frame with the new settings holds, to the bit, and after
//   the last of them the stream goes on as that one;
// - in between, a crossfade: next to the old side nearly the old, next to the new side nearly
//   the new (no edge), while the two are far apart;
// - the same settings again from the first frame: the ring ends as it was, to the bit;
// - a frame not rendered yet: nothing; one before the first, or no longer in the ring: from the
//   earliest there is; again during it: from there, back to where the stream was.
// The layer streams by two fours (their loops for arm64: the layer's spectrum, a band's weights,
// the windowed sums, the rings' halves) against the build's own loops (of eight, where it has
// AVX2): every sample of every band's ring the same bits, and what read() hands out. A layer and
// the whole, with and without sub-bands, the pitched share's gain at 1 and not, frames rendered
// again over what the rings hold (the halves read back, mixed, stored again).
void testLayerStreamFours()
{
    const int sr = 48000;
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 6.0);
    gss::TimeBandLayout bands;
    bands.build (sr, asset.fftSize, gss::timeBandSemitones (0.4f));
    const std::int64_t hop = asset.hop;
    long long compared = 0, differing = 0;
    double peak = 0.0;
    int cases = 0;
    for (int mode = 0; mode < 2; ++mode)
        for (int which = 0; which < 4; ++which)
        {
            const gss::TimeBandLayout* layout = mode == 0 ? nullptr : &bands;
            gss::LayerStreamSettings s;
            s.steps = which == 1 ? -3 : 2;
            s.snapStrength = which == 2 ? 0.4f : 1.0f;
            s.pitchedGain = which == 1 ? 0.7f : 1.0f;
            s.staticGain = which == 3 ? 0.5f : 1.0f;
            s.withStatic = which != 2;
            const int layer = which == 3 ? gss::LayerStream::wholeLayer : which % asset.numLayers;
            gss::LayerStream own, fours;
            fours.setFoursForTests (true);
            for (gss::LayerStream* stream : { &own, &fours })
            {
                stream->prepare (asset, layer, 1 << 18, gss::timeBandSemitones (0.6f));
                stream->start (s, 20, layout);
            }
            const auto compare = [&] {
                for (int b = 0; b < own.numBands(); ++b)
                {
                    const gss::GrainSource a = own.grainSource (b), o = fours.grainSource (b);
                    CHECK (a.validFrom == o.validFrom && a.readyEnd == o.readyEnd && a.mask == o.mask);
                    for (std::int64_t q = a.validFrom; q < a.readyEnd; ++q)
                        for (int c = 0; c < 2; ++c)
                        {
                            const auto i = static_cast<std::size_t> (q) & a.mask;
                            differing += a.ring16[c][i] != o.ring16[c][i] ? 1 : 0;
                            ++compared;
                            peak = std::max (peak, static_cast<double> (std::abs (ringSample (a, c, q))));
                        }
                }
                if (layout == nullptr)
                {
                    const gss::GrainSource a = own.grainSource (0);
                    const auto from = a.validFrom + 37;  // (not at an eight: both whole eights and what is left over)
                    const int count = static_cast<int> (std::min<std::int64_t> (a.readyEnd - from, 9001));
                    std::vector<float> l1 (static_cast<std::size_t> (count)), r1 (l1.size()), l2 (l1.size()), r2 (l1.size());
                    own.read (from, count, l1.data(), r1.data());
                    fours.read (from, count, l2.data(), r2.data());
                    differing += std::memcmp (l1.data(), l2.data(), l1.size() * sizeof (float)) != 0 ? 1 : 0;
                    differing += std::memcmp (r1.data(), r2.data(), r1.size() * sizeof (float)) != 0 ? 1 : 0;
                    compared += 2;
                }
            };
            for (int frame = 0; frame < 60; ++frame)
            {
                own.renderFrame();
                fours.renderFrame();
            }
            compare();
            // Rendered again from a frame back, with another snap strength.
            for (gss::LayerStream* stream : { &own, &fours })
            {
                stream->setSnapStrength (0.25f);
                const int again = stream->renderAgainFrom (60);
                for (int j = 0; j < again + 6; ++j)
                    stream->renderFrame();
            }
            compare();
            ++cases;
        }
    (void) hop;
    std::printf ("  layer streams by fours: %lld of %lld ring samples and reads differ in any bit from the build's own loops (%d cases, peak %.2f)\n", differing, compared, cases, peak);
    CHECK (differing == 0 && compared > 1000000 && peak > 0.01);
}

void testLayerStreamRenderAgain()
{
    const int sr = 48000;
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 6.0);
    gss::TimeBandLayout bands;
    bands.build (sr, asset.fftSize, gss::timeBandSemitones (0.4f));
    const std::int64_t hop = asset.hop, n = asset.fftSize;
    gss::LayerStreamSettings was;
    was.steps = 2;
    was.snapStrength = 1.0f;
    gss::LayerStreamSettings now = was;
    now.snapStrength = 0.3f;
    const int first = 30, head = 80, from = 50, more = 10;
    for (int mode = 0; mode < 2; ++mode)
    {
        const gss::TimeBandLayout* layout = mode == 0 ? nullptr : &bands;
        gss::LayerStream again, old, fresh;
        for (gss::LayerStream* stream : { &again, &old, &fresh })
            stream->prepare (asset, 1, 1 << 18, gss::timeBandSemitones (0.6f));
        again.start (was, first, layout);
        old.start (was, first, layout);
        fresh.start (now, from, layout);
        for (int f = first; f < head; ++f)
        {
            again.renderFrame();
            old.renderFrame();
        }
        for (int f = from; f < head + more; ++f)
            fresh.renderFrame();
        const std::int64_t ready = again.readyEnd(), valid = again.validFrom();
        again.setSnapStrength (now.snapStrength);
        const int frames = again.renderAgainFrom (from);
        CHECK (frames == head - from && again.framesAgain() == frames && again.nextFrame() == from);
        bool kept = true, asOld = true, asFresh = true, sound = true;
        double oldEdge = 0.0, freshEdge = 0.0, peak = 0.0, apart = 0.0;
        for (int j = 0; j <= frames; ++j)  // after j frames rendered again
        {
            if (j > 0)
                again.renderFrame();
            kept = kept && again.readyEnd() == ready && again.validFrom() == valid && again.framesAgain() == frames - j;
            for (int b = 0; b < again.numBands(); ++b)
            {
                const gss::GrainSource a = again.grainSource (b), o = old.grainSource (b), f = fresh.grainSource (b);
                const auto down = static_cast<std::int64_t> (std::lround (1.0 / a.rate));
                const std::int64_t passStart = (from * hop - n / 2) / down, complete = ((from - 1) * hop + n / 2) / down;
                const std::int64_t next = ((from + j) * hop - n / 2) / down;  // the next frame's start
                const std::int64_t reached = j > 0 ? ((from + j - 1) * hop + n / 2) / down : passStart;  // the last frame's end
                const std::int64_t edge = n / 64 / down;
                kept = kept && a.readyEnd == o.readyEnd && a.validFrom == o.validFrom;
                for (std::int64_t q = a.validFrom; q < a.readyEnd; ++q)
                    for (int c = 0; c < 2; ++c)
                    {
                        const float av = ringSample (a, c, q), ov = ringSample (o, c, q), fv = ringSample (f, c, q);
                        sound = sound && std::isfinite (av);
                        peak = std::fmax (peak, std::abs (static_cast<double> (ov)));
                        if (q >= complete)
                            apart = std::fmax (apart, std::abs (static_cast<double> (ov) - fv));
                        if (q < passStart || q >= reached)
                            asOld = asOld && av == ov;
                        else if (q >= complete && q < next)
                            asFresh = asFresh && av == fv;
                        else
                        {
                            if (q >= reached - edge || q < passStart + edge)
                                oldEdge = std::fmax (oldEdge, std::abs (static_cast<double> (av) - ov));
                            if (j >= 3 && ((q >= next && q < next + edge) || (q < complete && q >= complete - edge)))
                                freshEdge = std::fmax (freshEdge, std::abs (static_cast<double> (av) - fv));
                        }
                    }
            }
        }
        CHECK (again.framesAgain() == 0 && again.nextFrame() == head);
        for (int f = 0; f < more; ++f)
            again.renderFrame();
        bool onAsFresh = again.readyEnd() == fresh.readyEnd() && again.nextFrame() == fresh.nextFrame();
        for (int b = 0; b < again.numBands(); ++b)
        {
            const gss::GrainSource a = again.grainSource (b), f = fresh.grainSource (b);
            for (std::int64_t q = f.validFrom; q < a.readyEnd; ++q)
                for (int c = 0; c < 2; ++c)
                    onAsFresh = onAsFresh && ringSample (a, c, q) == ringSample (f, c, q);
        }
        std::printf ("  rendered again (%s): %d frames; the ring's range %s; untouched parts %s, behind the frames %s a fresh stream's, "
                     "on from there %s; next to the old side %.1e of the peak off it, next to the new %.1e (the two up to %.2f apart)\n",
                     mode == 0 ? "full band" : "sub-bands", frames, kept ? "kept" : "MOVED", asOld ? "as they were" : "CHANGED",
                     asFresh ? "exactly" : "NOT", onAsFresh ? "the same" : "DIFFERENT", oldEdge / peak, freshEdge / peak, apart / peak);
        CHECK (kept && sound && asOld && asFresh && onAsFresh);
        CHECK (oldEdge < 2e-3 * peak && freshEdge < 2e-3 * peak && apart > 0.05 * peak);

        // The same settings again, from the first frame.
        gss::LayerStream same;
        same.prepare (asset, 1, 1 << 18, gss::timeBandSemitones (0.6f));
        same.start (was, first, layout);
        for (int f = first; f < head; ++f)
            same.renderFrame();
        const int all = same.renderAgainFrom (first - 7);  // (before its first frame: from the first)
        CHECK (all == head - first && same.nextFrame() == first);
        double off = 0.0, power = 0.0;
        bool identical = true;
        for (int f = 0; f < all; ++f)
        {
            same.renderFrame();
            if (f + 1 != all / 2 && f + 1 != all)
                continue;
            for (int b = 0; b < same.numBands(); ++b)
            {
                const gss::GrainSource a = same.grainSource (b), o = old.grainSource (b);
                for (std::int64_t q = a.validFrom; q < a.readyEnd; ++q)
                    for (int c = 0; c < 2; ++c)
                    {
                        const double av = ringSample (a, c, q), ov = ringSample (o, c, q);
                        if (f + 1 == all)
                            identical = identical && av == ov;
                        else
                        {
                            off += (av - ov) * (av - ov);
                            power += ov * ov;
                        }
                    }
            }
        }
        std::printf ("    the same settings from the first frame: half way %.1f dB off what it was, at the end %s\n",
                     10.0 * std::log10 (off / (power + 1e-30) + 1e-30), identical ? "identical" : "DIFFERENT");
        CHECK (all > 0 && identical && off < 0.04 * power);

        // Nothing for a frame not rendered yet; again during it; a ring that no longer holds the frame.
        CHECK (same.renderAgainFrom (head) == 0 && same.renderAgainFrom (head + 5) == 0 && same.nextFrame() == head && same.framesAgain() == 0);
        gss::LayerStream twice, later;
        twice.prepare (asset, 1, 1 << 18, gss::timeBandSemitones (0.6f));
        later.prepare (asset, 1, 1 << 18, gss::timeBandSemitones (0.6f));
        twice.start (was, first, layout);
        later.start (now, from + 3, layout);
        for (int f = first; f < head; ++f)
            twice.renderFrame();
        for (int f = from + 3; f < head; ++f)
            later.renderFrame();
        twice.setSnapStrength (0.6f);
        twice.renderAgainFrom (from - 4);
        for (int f = 0; f < 11; ++f)
            twice.renderFrame();
        twice.setSnapStrength (now.snapStrength);
        const int second = twice.renderAgainFrom (from + 3);
        CHECK (second == head - (from + 3) && twice.framesAgain() == second);
        for (int f = 0; f < second; ++f)
            twice.renderFrame();
        bool secondAsFresh = second > 0 && twice.nextFrame() == head && twice.framesAgain() == 0;
        for (int b = 0; b < twice.numBands(); ++b)
        {
            const gss::GrainSource a = twice.grainSource (b), f = later.grainSource (b);
            secondAsFresh = secondAsFresh && a.readyEnd == f.readyEnd;
            for (std::int64_t q = f.validFrom; q < a.readyEnd; ++q)
                for (int c = 0; c < 2; ++c)
                    secondAsFresh = secondAsFresh && ringSample (a, c, q) == ringSample (f, c, q);
        }
        gss::LayerStream small;
        small.prepare (asset, 1, 1 << 15, gss::timeBandSemitones (0.6f));
        small.start (was, first, layout);
        for (int f = first; f < head; ++f)
            small.renderFrame();
        const int some = small.renderAgainFrom (first + 2);
        const bool inRing = some > 0 && some < head - (first + 2)
                         && small.nextFrame() * hop - n / 2 >= small.readyEnd() - static_cast<std::int64_t> (small.ringLength());
        std::printf ("    again during it: %s a fresh stream's from there; a ring of %d samples: %d frames again (from frame %d)\n",
                     secondAsFresh ? "exactly" : "NOT", static_cast<int> (small.ringLength()), some, small.nextFrame());
        CHECK (secondAsFresh && inRing);
    }
}

// The voice's side of it (TimeVoice::setLive, render; 2026-11-13, ARCHITECTURE 13.15): a new snap
// strength while the grains would take long to read their way to frames rendered with it, or
// while it costs no grain anything (a slow playhead, a still one: TimeVoice::snapAgainAfter,
// snapAgainRate) has the streams render again what the
// grains read, from their earliest read on, a few frames a block (owed like a range that grew:
// none of them at once), instead of the note starting again. So:
// - up to the change the voice sounds as one never changed, to the sample;
// - a still playhead: once the frames are rendered again and the grains born before have ended,
//   it sounds as a voice that had the new strength from its start, to the sample (the streams
//   began where they begin again), with no grain held or moved;
// - the strength moved every block for a second, then left: the same, after the last change;
// - with helper threads: the same samples;
// - a slow playhead, or a fast one with little to read (short grains, no spray): rendered again
//   too, no grain held, and as loud after as the voice that always had it;
// - a playhead that would have waited long and moves on by more than a frame meanwhile (speed
//   0.3, a wide spray): rendered again, some grains held at the edge while it is;
// - a playhead at speed 1 with a wide spray: nothing rendered again (the frames rendered next
//   bring it, as before).
void testTimeVoiceSnapAgain()
{
    const int sr = 48000, block = 256;
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 6.0);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    gss::RealtimeWorkers workers;
    workers.start (2);
    struct Case
    {
        const char* name;
        float shape;
        double spray, speed;
        bool again, noneHeld;
    };
    const Case cases[] = { { "still, shape 0", 0.0f, 0.02, 0.0, true, true }, { "still, shape 0.4, spray 0.3", 0.4f, 0.3, 0.0, true, true },
                           { "speed 0.1, shape 0.2", 0.2f, 0.05, 0.1, true, true }, { "speed 0.5, shape 0", 0.0f, 0.02, 0.5, true, true },
                           { "speed 0.3, shape 0.4, spray 0.4", 0.4f, 0.4, 0.3, true, false },
                           { "speed 1, shape 0, spray 0.3", 0.0f, 0.3, 1.0, false, true } };
    const double seconds = 4.0;
    struct Played
    {
        std::vector<float> out;        // left, then right
        std::int64_t atOnce = 0;       // frames the grains needed at once, after the first quarter second
        std::int64_t mostAhead = 0;    // the most frames a block rendered at its end
        std::int64_t again = 0;        // frames booked to render again
        bool seenAgain = false;
        int held = 0, displaced = 0, streams = 0;
    };
    const auto play = [&] (const Case& c, float (*strengthAt) (double), gss::RealtimeWorkers* helpers) {
        gss::GrainSettings g;
        g.startSec = 2.5;
        g.shape = c.shape;
        g.spraySec = c.spray;
        g.speed = c.speed;
        gss::LayerStreamSettings s;
        s.steps = 2;
        s.snapStrength = strengthAt (0.0);
        gss::TimeVoice voice;
        voice.prepare (asset, gss::TimeVoice::ringSamplesFor (sr, asset.fftSize, asset.hop, 0.4), &layouts);
        voice.setHelpers (helpers);
        voice.start (g, s, 21);
        const auto total = static_cast<std::size_t> (seconds * sr);
        std::vector<float> l (total, 0.0f), r (total, 0.0f);
        Played p;
        p.streams = voice.numStreams();
        float strength = s.snapStrength;
        for (std::size_t done = 0; done < total; done += static_cast<std::size_t> (block))
        {
            const double t = static_cast<double> (done) / sr;
            if (strengthAt (t) != strength)
            {
                strength = strengthAt (t);
                voice.setLive (g, nullptr, strength);
            }
            voice.render (l.data() + done, r.data() + done, static_cast<int> (std::min<std::size_t> (static_cast<std::size_t> (block), total - done)));
            const gss::TimeVoice::Work w = voice.takeWork();
            p.again += w.againFrames;
            if (t >= 0.25)
            {
                p.atOnce += w.fillFrames;
                p.mostAhead = std::max (p.mostAhead, w.aheadFrames);
            }
            for (int k = 0; k < voice.numStreams(); ++k)
                p.seenAgain = p.seenAgain || voice.stream (k).framesAgain() > 0;
        }
        p.held = voice.grains().heldGrains();
        p.displaced = voice.grains().displacedGrains();
        l.insert (l.end(), r.begin(), r.end());
        p.out = std::move (l);
        return p;
    };
    const auto never = [] (double) { return 1.0f; };
    const auto always = [] (double) { return 0.3f; };
    const auto step = [] (double t) { return t < 0.5 ? 1.0f : 0.3f; };
    const auto swept = [] (double t) {
        return t < 0.5 ? 1.0f : t < 1.5 ? 0.65f + 0.35f * static_cast<float> (std::cos (6.283185307179586 * 3.0 * (t - 0.5))) : 0.3f;
    };
    const auto total = static_cast<std::size_t> (seconds * sr);
    // The last sample (of either channel) at which two renders differ, in seconds (-1: nowhere).
    const auto lastApart = [&] (const std::vector<float>& a, const std::vector<float>& b) {
        double last = -1.0;
        for (std::size_t i = 0; i < total; ++i)
            if (a[i] != b[i] || a[total + i] != b[total + i])
                last = static_cast<double> (i) / sr;
        return last;
    };
    const auto firstApart = [&] (const std::vector<float>& a, const std::vector<float>& b) {
        for (std::size_t i = 0; i < total; ++i)
            if (a[i] != b[i] || a[total + i] != b[total + i])
                return static_cast<double> (i) / sr;
        return seconds;
    };
    const auto power = [&] (const std::vector<float>& x, double fromSec) {
        double sum = 0.0;
        for (auto i = static_cast<std::size_t> (fromSec * sr); i < total; ++i)
            sum += static_cast<double> (x[i]) * x[i] + static_cast<double> (x[total + i]) * x[total + i];
        return sum;
    };
    for (const Case& c : cases)
    {
        const Played old = play (c, never, nullptr), fresh = play (c, always, nullptr), stepped = play (c, step, nullptr);
        const double same = firstApart (stepped.out, old.out), settled = lastApart (stepped.out, fresh.out);
        const double level = 10.0 * std::log10 (power (stepped.out, 3.0) / power (fresh.out, 3.0));
        std::printf ("  snap 1 -> 0.3 at 0.5 s (%s, %d streams): %lld frames again; as never changed up to %.3f s; as always 0.3 from %.3f s on; "
                     "%lld frames at once, at most %lld at a block's end; %d grains held, %d moved (always 0.3: %d); the last second %+.2f dB\n",
                     c.name, stepped.streams, static_cast<long long> (stepped.again), same, settled,
                     static_cast<long long> (stepped.atOnce), static_cast<long long> (stepped.mostAhead), stepped.held, stepped.displaced,
                     fresh.displaced, level);
        CHECK (same >= 0.5 - 1e-9);
        if (! c.again)
        {
            CHECK (stepped.again == 0 && ! stepped.seenAgain);
            continue;
        }
        CHECK (same < 0.5 + 0.1);  // (heard at once: the grains born from then on)
        CHECK (stepped.again > 0 && stepped.seenAgain && stepped.atOnce == 0 && stepped.mostAhead <= stepped.streams + 2);
        CHECK (std::abs (level) < 1.0 && (! c.noneHeld || stepped.held == 0));
        const Played helped = play (c, step, &workers);
        CHECK (helped.out == stepped.out && helped.again == stepped.again);
        if (c.speed > 0.0)
            continue;
        CHECK (settled >= 0.5 && settled < 2.5 && stepped.held == 0 && stepped.displaced == fresh.displaced);
        const Played moved = play (c, swept, nullptr);
        const double movedSettled = lastApart (moved.out, fresh.out);
        const bool movedHelped = play (c, swept, &workers).out == moved.out;
        std::printf ("    moved every block from 0.5 to 1.5 s, then 0.3: %lld frames again, %lld at once, at most %lld at a block's end; "
                     "as always 0.3 from %.3f s on; with 2 helpers %s\n", static_cast<long long> (moved.again),
                     static_cast<long long> (moved.atOnce), static_cast<long long> (moved.mostAhead), movedSettled,
                     movedHelped ? "the same" : "DIFFERENT");
        CHECK (moved.again > stepped.again && moved.atOnce == 0 && moved.mostAhead <= moved.streams + 2);
        CHECK (movedSettled >= 1.5 && movedSettled < 3.5 && moved.held == 0 && movedHelped);
    }

    // Streams further on than their grains read (the playhead moved and then stopped, the spray
    // made narrower): a round ends there all the same (every frame up to where the stream was),
    // none of it at once, and the next change gets a round of its own.
    {
        gss::GrainSettings g;
        g.startSec = 2.5;
        g.spraySec = 0.3;
        g.speed = 0.5;
        gss::LayerStreamSettings s;
        s.steps = 2;
        gss::TimeVoice voice;
        voice.prepare (asset, gss::TimeVoice::ringSamplesFor (sr, asset.fftSize, asset.hop, 0.4), &layouts);
        voice.start (g, s, 21);
        std::vector<float> l (static_cast<std::size_t> (sr), 0.0f), r (l.size(), 0.0f);
        std::int64_t again[2] {}, atOnce = 0;
        int left[2] {};
        const auto run = [&] (double seconds, std::int64_t* booked) {
            for (int done = 0; done < static_cast<int> (seconds * sr); done += block)
            {
                voice.render (l.data(), r.data(), block);
                const gss::TimeVoice::Work w = voice.takeWork();
                if (booked != nullptr)
                {
                    *booked += w.againFrames;
                    atOnce += w.fillFrames;
                }
            }
            int still = 0;
            for (int k = 0; k < voice.numStreams(); ++k)
                still += voice.stream (k).framesAgain();
            return still;
        };
        run (0.5, nullptr);
        g.speed = 0.0;
        g.spraySec = 0.02;
        voice.setLive (g, nullptr, 1.0f);
        run (0.25, nullptr);
        voice.setLive (g, nullptr, 0.6f);
        left[0] = run (1.0, &again[0]);
        voice.setLive (g, nullptr, 0.3f);
        left[1] = run (1.0, &again[1]);
        std::printf ("  streams ahead of their grains (stopped, the spray narrowed): %lld frames again for the first change (%d left after a second), "
                     "%lld for the next (%d left), %lld at once\n", static_cast<long long> (again[0]), left[0],
                     static_cast<long long> (again[1]), left[1], static_cast<long long> (atOnce));
        CHECK (again[0] > 0 && left[0] == 0 && again[1] > 0 && left[1] == 0 && atOnce == 0);
        // The range made narrower in the middle of a round: what is left of it stays owed.
        g.spraySec = 0.3;
        voice.setLive (g, nullptr, 0.3f);
        run (1.0, nullptr);
        voice.setLive (g, nullptr, 0.9f);
        std::int64_t third = 0;
        const int midway = run (2.0 * block / sr, &third);
        g.spraySec = 0.02;
        voice.setLive (g, nullptr, 0.9f);
        const int after = run (1.0, &third);
        std::printf ("    the spray narrowed two blocks into a round of %lld frames (%d still to render): %lld at once, %d left after a second\n",
                     static_cast<long long> (third), midway, static_cast<long long> (atOnce), after);
        CHECK (third > 0 && midway > 6 && atOnce == 0 && after == 0);
    }
}

// A voice's first block (2026-11-13, ARCHITECTURE 13.17; seen in a test log from a host: every
// heavy block there was a new voice's first, the audio thread rendering a dozen frames ahead in
// it). Nothing is planned yet for a new voice's first piece, so its frames ahead used to be
// rendered there and then; now they wait for the plan at that render()'s end, like every later
// piece's. So, after a note's fill:
// - with helper threads, the first block renders no frame on the calling thread;
// - without, the frames are rendered at the block's end, as they were;
// - the samples are the same with helpers and without, and no grain is moved or held for it;
// - a block longer than a piece is the same with helpers and without too;
// - the fill is the instrument's (512 samples ahead, whatever the block), and in the last case
//   the speed and the snap strength are set between the fill and the first block (what was
//   filled is then owed again and more is needed: nothing rendered at once all the same).
void testNewVoiceFirstBlock()
{
    const int sr = 48000;
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 6.0);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    gss::RealtimeWorkers workers;
    workers.start (2);
    struct Case
    {
        const char* name;
        float shape;
        double spray, speed;
        float octaves;
        bool setBetween;
    };
    const Case cases[] = { { "speed 1, shape 0", 0.0f, 0.15, 1.0, 0.0f, false }, { "speed 4, shape 0.4, spray 0.3", 0.4f, 0.3, 4.0, 0.0f, false },
                           { "speed 0.5, shape 0.2, octave grains", 0.2f, 0.05, 0.5, 0.4f, false },
                           { "speed 0.2 -> 2 and snap 1 -> 0.3 after the fill, shape 0.3", 0.3f, 0.1, 0.2, 0.0f, true } };
    struct Played
    {
        std::vector<float> out;
        std::int64_t firstAhead = 0, laterAhead = 0, atOnce = 0;
        int moved = 0;
    };
    for (const Case& c : cases)
    {
        const auto play = [&] (gss::RealtimeWorkers* helpers, int block) {
            gss::GrainSettings g;
            g.startSec = 1.5;
            g.shape = c.shape;
            g.spraySec = c.spray;
            g.speed = c.speed;
            g.octaveProbability = c.octaves;
            gss::LayerStreamSettings s;
            s.steps = 2;
            gss::TimeVoice voice;
            voice.prepare (asset, gss::TimeVoice::ringSamplesFor (sr, asset.fftSize, asset.hop, 0.4), &layouts);
            voice.setHelpers (helpers);
            voice.start (g, s, 33);
            for (int k = 0; k < voice.numStreams(); ++k)
                voice.fill (k, 512);  // (a note's start, as the instrument fills it: Instrument::fillAhead)
            if (c.setBetween)
            {
                g.speed = 2.0;
                voice.setLive (g, nullptr, 0.3f);
            }
            voice.takeWork();
            const auto total = static_cast<std::size_t> (sr);
            std::vector<float> l (total, 0.0f), r (total, 0.0f);
            Played p;
            for (std::size_t done = 0; done < total; done += static_cast<std::size_t> (block))
            {
                voice.render (l.data() + done, r.data() + done, static_cast<int> (std::min<std::size_t> (static_cast<std::size_t> (block), total - done)));
                const gss::TimeVoice::Work w = voice.takeWork();
                (done == 0 ? p.firstAhead : p.laterAhead) += w.aheadFrames;
                p.atOnce += w.fillFrames;
            }
            p.moved = voice.grains().displacedGrains() + voice.grains().heldGrains();
            l.insert (l.end(), r.begin(), r.end());
            p.out = std::move (l);
            return p;
        };
        const Played helped = play (&workers, 256), alone = play (nullptr, 256);
        const Played helpedLong = play (&workers, 1024), aloneLong = play (nullptr, 1024);
        const int allowed = c.setBetween ? 1000000 : 0;  // (a range grown before the first block: grains held, as 13.12 has it)
        std::printf ("  a new voice's first block (%s): frames rendered on the calling thread in it: %lld with 2 helpers, %lld without; in the "
                     "blocks after: %lld, %lld; at once %lld; with helpers %s without; blocks of 1024 %s; %d grains moved or held\n", c.name,
                     static_cast<long long> (helped.firstAhead), static_cast<long long> (alone.firstAhead), static_cast<long long> (helped.laterAhead),
                     static_cast<long long> (alone.laterAhead), static_cast<long long> (helped.atOnce + alone.atOnce),
                     helped.out == alone.out ? "the same as" : "DIFFERENT FROM", helpedLong.out == aloneLong.out ? "the same" : "DIFFERENT",
                     helped.moved + alone.moved + helpedLong.moved + aloneLong.moved);
        CHECK (helped.firstAhead == 0 && alone.firstAhead > 0 && alone.laterAhead > 0);
        CHECK (helped.out == alone.out && helpedLong.out == aloneLong.out);
        CHECK (helped.moved + alone.moved + helpedLong.moved + aloneLong.moved <= allowed && helped.atOnce + alone.atOnce == 0);
        CHECK (helped.moved == alone.moved && helpedLong.moved == aloneLong.moved);
    }
}

// Helper threads: every job pushed runs exactly once, whoever takes it; a full queue refuses
// a push whole; stop() runs what is still queued.
struct CountingJobs
{
    std::vector<std::atomic<int>> runs;
    std::atomic<int> done { 0 };
    explicit CountingJobs (int n) : runs (static_cast<std::size_t> (n)) {}
    static void run (void* context, int index) noexcept
    {
        auto* self = static_cast<CountingJobs*> (context);
        self->runs[static_cast<std::size_t> (index)].fetch_add (1);
        self->done.fetch_add (1);
    }
};

void testRealtimeWorkers()
{
    gss::RealtimeWorkers workers;
    workers.start (3);
    std::mt19937 rng (3);
    bool exact = true;
    for (int round = 0; round < 200; ++round)
    {
        const int count = 1 + static_cast<int> (rng() % 120);
        CountingJobs jobs (count);
        CHECK (workers.push (&CountingJobs::run, &jobs, count));
        while (jobs.done.load() < count)
            if (! workers.runOne())  // the caller helps, as the audio thread does when it waits
                std::this_thread::yield();
        for (auto& r : jobs.runs)
            exact = exact && r.load() == 1;
    }
    CHECK (exact);
    // Contention: short jobs that keep all four threads claiming at once.
    {
        struct Busy
        {
            std::vector<std::atomic<int>> runs = std::vector<std::atomic<int>> (64);
            std::atomic<int> done { 0 };
            static void run (void* context, int index) noexcept
            {
                auto* self = static_cast<Busy*> (context);
                volatile int spin = 0;
                for (int k = 0; k < 300; ++k)
                    spin = spin + k;
                self->runs[static_cast<std::size_t> (index)].fetch_add (1);
                self->done.fetch_add (1);
            }
        };
        bool once = true;
        for (int round = 0; round < 3000; ++round)
        {
            Busy jobs;
            CHECK (workers.push (&Busy::run, &jobs, 64));
            while (jobs.done.load() < 64)
                workers.runOne();
            for (auto& r : jobs.runs)
                once = once && r.load() == 1;
        }
        CHECK (once);
    }
    // The helpers alone finish the jobs (they are woken; the caller does not help).
    {
        CountingJobs jobs (40);
        CHECK (workers.push (&CountingJobs::run, &jobs, 40));
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds (2);
        while (jobs.done.load() < 40 && std::chrono::steady_clock::now() < until)
            std::this_thread::yield();
        CHECK (jobs.done.load() == 40);
    }
    // A push that does not fit is refused whole.
    gss::RealtimeWorkers idle;  // no threads: nothing takes the jobs
    CountingJobs many (gss::RealtimeWorkers::capacity);
    CHECK (idle.push (&CountingJobs::run, &many, gss::RealtimeWorkers::capacity - 10));
    CHECK (! idle.push (&CountingJobs::run, &many, 11) && idle.queued() == gss::RealtimeWorkers::capacity - 10);
    CountingJobs rest (10);
    CHECK (idle.push (&CountingJobs::run, &rest, 10) && idle.queued() == gss::RealtimeWorkers::capacity);  // exactly full
    CHECK (! idle.push (&CountingJobs::run, &rest, 1));
    while (idle.runOne())
    {
    }
    CHECK (many.done.load() == gss::RealtimeWorkers::capacity - 10 && rest.done.load() == 10);
    // stop() runs whatever is still queued.
    CountingJobs late (50);
    gss::RealtimeWorkers stopping;
    stopping.start (1);
    CHECK (stopping.push (&CountingJobs::run, &late, 50));
    stopping.stop();
    CHECK (late.done.load() == 50);
}

// What each helper is given to run before every job it takes (2026-11-17; the plug-in: the host's
// audio workgroup, joined again where it has changed, macOS): made on the helper, run on it,
// destroyed on it; a helper that is busy, never sleeping, still runs it between its jobs; and
// wakeAll() brings it to helpers that have no job to take.
void testWorkersBeforeJob()
{
    static std::atomic<int> generation, made, alive, elsewhere, staleTwice, staleOnce, ran;
    static std::array<std::atomic<int>, 8> seenBy;
    static thread_local int seenHere = -1, staleRun = 0;
    generation = 0;
    made = alive = elsewhere = staleTwice = staleOnce = ran = 0;
    for (auto& s : seenBy)
        s = -1;
    struct State
    {
        std::thread::id home = std::this_thread::get_id();
        int index = made.fetch_add (1);
        State() { alive.fetch_add (1); }
        ~State()
        {
            if (std::this_thread::get_id() != home)
                elsewhere.fetch_add (1);
            alive.fetch_sub (1);
        }
    };
    struct Round
    {
        int pushedAt = 0;  // the generation when its jobs were pushed
        std::atomic<int> done { 0 };
        static void run (void* context, int) noexcept
        {
            auto* self = static_cast<Round*> (context);
            volatile int spin = 0;
            for (int k = 0; k < 4000; ++k)
                spin = spin + k;
            // A job pushed after a change may be taken by a helper that looked just before it;
            // the next one that helper takes may not: it has looked again in between.
            if (seenHere < self->pushedAt)
            {
                staleOnce.fetch_add (1);
                if (++staleRun >= 2)
                    staleTwice.fetch_add (1);
            }
            else
                staleRun = 0;
            ran.fetch_add (1);
            self->done.fetch_add (1);
        }
    };
    const int threads = 3, rounds = 400, each = 24;
    {
        gss::RealtimeWorkers workers;
        workers.start (threads, {}, [] {
            auto state = std::make_shared<State>();
            return gss::RealtimeWorkers::BeforeJob ([state] {
                if (std::this_thread::get_id() != state->home)
                    elsewhere.fetch_add (1);
                seenHere = generation.load();
                seenBy[static_cast<std::size_t> (state->index)].store (seenHere);
            });
        });
        // (Each helper makes its own as its thread starts: all there before the first job.)
        const auto startUntil = std::chrono::steady_clock::now() + std::chrono::seconds (20);
        while (made.load() < threads && std::chrono::steady_clock::now() < startUntil)
            std::this_thread::yield();
        // Busy helpers: the next round is pushed, after a change, while they still work on the last.
        std::vector<Round> all (static_cast<std::size_t> (rounds));
        for (auto& round : all)
        {
            round.pushedAt = generation.fetch_add (1) + 1;
            while (! workers.push (&Round::run, &round, each))
                std::this_thread::yield();
        }
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds (20);
        while (ran.load() < rounds * each && std::chrono::steady_clock::now() < until)
            std::this_thread::yield();
        CHECK (ran.load() == rounds * each);
        CHECK (made.load() == threads && alive.load() == threads);
        CHECK (staleTwice.load() == 0);
        std::printf ("  (before each job: %d jobs over %d changes; taken by a helper that had looked just before the change: %d, twice running: %d)\n",
                     ran.load(), rounds, staleOnce.load(), staleTwice.load());
        // No job to take: wakeAll() has every helper look (a helper may take two wake-ups and
        // another none, hence again until all have).
        const int now = generation.fetch_add (1) + 1;
        const auto seenByAll = [&] {
            for (int i = 0; i < threads; ++i)
                if (seenBy[static_cast<std::size_t> (i)].load() != now)
                    return false;
            return true;
        };
        const auto wakeUntil = std::chrono::steady_clock::now() + std::chrono::seconds (5);
        while (! seenByAll() && std::chrono::steady_clock::now() < wakeUntil)
        {
            workers.wakeAll();
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        }
        CHECK (seenByAll());
        workers.stop();
        // Each helper's own was destroyed on it, before the thread ended.
        CHECK (alive.load() == 0 && elsewhere.load() == 0);
        // Without threads: nothing to wake, nothing made.
        workers.wakeAll();
        CHECK (made.load() == threads);
    }
}

// A phrase on an instrument: notes (key, steps, at seconds, length seconds), rendered in blocks.
struct PhraseNote
{
    int key, steps;
    double at, length;
};

std::vector<float> playPhrase (gss::Instrument& instrument, const std::vector<PhraseNote>& notes, int sr, double seconds, int block)
{
    const auto total = static_cast<std::int64_t> (seconds * sr);
    std::vector<float> l (static_cast<std::size_t> (total), 0.0f), r (l.size(), 0.0f);
    for (std::int64_t at = 0; at < total; at += block)
    {
        const int n = static_cast<int> (std::min<std::int64_t> (block, total - at));
        for (const auto& note : notes)
        {
            const auto on = static_cast<std::int64_t> (note.at * sr), off = static_cast<std::int64_t> ((note.at + note.length) * sr);
            if (on >= at && on < at + n)
                instrument.noteOn (note.key, note.steps, 1.0f, static_cast<int> (on - at));
            if (off >= at && off < at + n)
                instrument.noteOff (note.key, static_cast<int> (off - at));
        }
        instrument.render (l.data() + at, r.data() + at, n);
    }
    l.insert (l.end(), r.begin(), r.end());
    return l;
}

// Offline the instrument waits for the helpers: the same render with or without them, for a
// time-only, a crossfaded and a tiles-only shape.
void testInstrumentOffline()
{
    const int sr = 48000;
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 6.0);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    gss::RealtimeWorkers workers;
    workers.start (3);
    const std::vector<PhraseNote> notes { { 60, 0, 0.05, 0.4 }, { 62, 2, 0.3, 0.5 }, { 64, 4, 0.9, 0.2 }, { 65, 5, 1.0, 0.6 } };
    for (float shape : { 0.3f, 0.5f, 0.8f })
    {
        gss::InstrumentSettings settings;
        settings.grains.shape = shape;
        settings.grains.startSec = 2.0;
        gss::Instrument inline_, helped;
        inline_.prepare (asset, layouts, nullptr);
        helped.prepare (asset, layouts, &workers);
        for (gss::Instrument* i : { &inline_, &helped })
        {
            i->setSettings (settings);
            i->setOffline (true);
        }
        const auto a = playPhrase (inline_, notes, sr, 2.2, 256), b = playPhrase (helped, notes, sr, 2.2, 256);
        double peak = 0.0;
        for (float v : a)
            peak = std::fmax (peak, std::abs (static_cast<double> (v)));
        std::printf ("  instrument, shape %.1f: offline with 3 helpers %s inline, peak %.2f, %d late, %d grains displaced\n", shape,
                     a == b ? "identical to" : "DIFFERS FROM", peak, helped.stats().lateNotes, helped.stats().displacedGrains);
        CHECK (a == b && peak > 0.01);
        CHECK (helped.stats().lateNotes == 0 && helped.stats().displacedGrains == 0 && helped.stats().notes == 4);
    }
}

// The frames ahead (ARCHITECTURE §11.13 the layer streams', §11.14 the tiles'): handed to the
// helpers between blocks or rendered on the calling thread, the same render, offline, with 0, 1
// or 3 helpers: blocks of changing size (the plan made for one length, the next another), the
// controls changed and the pitch bent while notes sound, many streams (random steps, A / B),
// tiles alone (Modern and Classic); and with the helper busy and the urgent queue full (every
// hand-out refused: rendered there and then) the same again. The display gets the same particles
// in the same order, and (Classic) the same bands after every block.
void testFramesAhead()
{
    const int sr = 48000;
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 6.0);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    gss::RealtimeWorkers one, three;
    one.start (1);
    three.start (3);
    const std::vector<PhraseNote> notes { { 60, 0, 0.05, 0.5 }, { 62, 2, 0.4, 0.5 }, { 64, 4, 0.95, 0.25 }, { 65, -3, 1.05, 0.7 } };
    const int blocks[] { 64, 256, 37, 512, 1000, 128, 300, 4096, 200 };
    struct Case
    {
        float shape;
        int steps;
        bool ab;
        bool classic = false;
        bool placed = false;  // stage 5a: clouds apart, spreading, far (Classic: the attacks' own), moved live
    };
    struct Jobs
    {
        static void nothing (void*, int) noexcept {}
        static void hold (void* flag, int) noexcept
        {
            while (! static_cast<std::atomic<bool>*> (flag)->load())
                std::this_thread::yield();
        }
    };
    struct Told final : gss::ParticleSink
    {
        std::vector<gss::Particle> got;
        void add (const gss::Particle& p) noexcept override
        {
            if (got.size() < got.capacity())
                got.push_back (p);
        }
    };
    struct Run
    {
        std::vector<float> out;
        gss::Instrument::Stats stats;
        std::vector<gss::Particle> particles;
        std::vector<double> bands;  // Classic: each block's bands (count, then where each reads)
        int tiles = 0;
    };
    const auto same = [] (const std::vector<gss::Particle>& a, const std::vector<gss::Particle>& b) {
        if (a.size() != b.size())
            return false;
        for (std::size_t i = 0; i < a.size(); ++i)
        {
            const gss::Particle &p = a[i], &q = b[i];
            if (p.kind != q.kind || p.backwards != q.backwards || p.slot != q.slot || p.layer != q.layer || p.sourceSec != q.sourceSec
                || p.spanSec != q.spanSec || p.lengthSec != q.lengthSec || p.loHz != q.loHz || p.hiHz != q.hiHz || p.gain != q.gain
                || p.x != q.x || p.z != q.z)
                return false;
        }
        return true;
    };
    for (const Case c : { Case { 0.3f, 0, false }, Case { 0.5f, 2, false }, Case { 0.3f, 1, true }, Case { 0.8f, 0, false },
                          Case { 0.8f, 1, true }, Case { 0.8f, 0, false, true }, Case { 0.5f, 1, true, false, true },
                          Case { 0.8f, 0, false, true, true } })
    {
        const auto render = [&] (gss::RealtimeWorkers* helpers) {
            gss::Instrument instrument;
            instrument.prepare (asset, c.ab ? &asset : nullptr, layouts, helpers, 256, 0, c.classic, c.steps);
            Told told;
            told.got.reserve (400000);
            instrument.setParticleSink (&told);
            gss::InstrumentSettings settings;
            settings.grains.shape = c.shape;
            settings.grains.startSec = 2.0;
            settings.randomSteps = c.steps;
            settings.mixB = c.ab ? 0.5f : 0.0f;
            if (c.classic)
            {
                settings.layerMode = gss::LayerMode::classic;
                settings.curves.offset.tilt = 0.5f;
                settings.curves.speed.tilt = 0.3f;
            }
            if (c.placed)
            {
                for (std::size_t k = 0; k < settings.places.size(); ++k)
                    settings.places[k] = { 0.8f * static_cast<float> (std::sin (static_cast<double> (k))), 0.4f * static_cast<float> (k % 3), 0.5f };
                settings.wholePlace = { -0.3f, 0.7f, 0.8f };
                settings.attackOwnPlace = c.classic;
                settings.attackPlace = { 0.5f, 0.2f, 0.3f };
            }
            instrument.setSettings (settings);
            instrument.setOffline (true);
            const auto total = static_cast<std::int64_t> (1.8 * sr);
            Run run;
            std::vector<float> l (static_cast<std::size_t> (total), 0.0f), r (l.size(), 0.0f);
            int b = 0;
            for (std::int64_t at = 0; at < total;)
            {
                const int n = static_cast<int> (std::min<std::int64_t> (blocks[b++ % std::size (blocks)], total - at));
                for (const auto& note : notes)
                {
                    const auto on = static_cast<std::int64_t> (note.at * sr), off = static_cast<std::int64_t> ((note.at + note.length) * sr);
                    if (on >= at && on < at + n)
                        instrument.noteOn (note.key, note.steps, 1.0f, static_cast<int> (on - at));
                    if (off >= at && off < at + n)
                        instrument.noteOff (note.key, static_cast<int> (off - at));
                }
                if (at < sr / 2 && at + n >= sr / 2)
                {
                    settings.grains.speed = 0.6;  // (live: the sounding note follows)
                    settings.grains.spraySec = 0.25;
                    settings.snapStrength = 0.5f;
                    settings.pitchedGain = 0.8f;
                    if (c.classic)
                        settings.curves.speed.tilt = -0.3f;
                    if (c.placed)
                    {
                        settings.places[0] = { 0.9f, 1.0f, 0.2f };
                        settings.wholePlace = { 0.4f, 0.1f, 0.3f };
                    }
                    instrument.setSettings (settings);
                    instrument.setPitchBend (1, 0.3f);
                }
                if (at < sr && at + n >= sr)
                    instrument.setPitchBend (0, -0.5f);
                instrument.render (l.data() + at, r.data() + at, n);
                if (c.classic)
                {
                    constexpr int most = 48;
                    float x[most] {};
                    double where[most] {}, spray[most] {};
                    const int count = instrument.displayBands (x, where, spray, most);
                    run.bands.push_back (count);
                    run.bands.insert (run.bands.end(), where, where + count);
                }
                at += n;
            }
            l.insert (l.end(), r.begin(), r.end());
            run.out = std::move (l);
            run.stats = instrument.stats();
            run.particles = told.got;
            for (const auto& p : told.got)
                run.tiles += p.kind == gss::Particle::Kind::tile ? 1 : 0;
            return run;
        };
        const Run alone = render (nullptr), byOne = render (&one), byThree = render (&three);
        // The helper busy (an urgent job holding it) and the urgent queue full: every hand-out refused.
        std::atomic<bool> release { false };
        CHECK (one.push (&Jobs::hold, &release, 1, gss::RealtimeWorkers::Priority::urgent));
        while (one.queued (gss::RealtimeWorkers::Priority::urgent) > 0)
            std::this_thread::yield();  // (the helper has it)
        CHECK (one.push (&Jobs::nothing, nullptr, gss::RealtimeWorkers::capacity, gss::RealtimeWorkers::Priority::urgent)
               && ! one.push (&Jobs::nothing, nullptr, 1, gss::RealtimeWorkers::Priority::urgent));
        const Run refused = render (&one);
        release.store (true);
        while (one.queued (gss::RealtimeWorkers::Priority::urgent) > 0)
            std::this_thread::yield();  // (the held job done before `release` goes)
        double peak = 0.0;
        for (float v : alone.out)
            peak = std::fmax (peak, std::abs (static_cast<double> (v)));
        const bool sounds = byOne.out == alone.out && byThree.out == alone.out && refused.out == alone.out;
        const bool shown = same (byOne.particles, alone.particles) && same (byThree.particles, alone.particles)
                        && same (refused.particles, alone.particles) && byOne.bands == alone.bands && byThree.bands == alone.bands
                        && refused.bands == alone.bands;
        std::printf ("  frames ahead, shape %.1f%s, random steps %d%s%s: 1 helper, 3 helpers, hand-outs refused: %s the render alone, %s"
                     " (peak %.2f, %zu particles, %d tiles, %zu band values, %d grains displaced)\n",
                     c.shape, c.classic ? " Classic" : "", c.steps, c.ab ? ", A/B" : "", c.placed ? ", placed" : "", sounds ? "identical to" : "DIFFER FROM",
                     shown ? "the same display" : "ANOTHER DISPLAY", peak, alone.particles.size(), alone.tiles, alone.bands.size(),
                     byThree.stats.displacedGrains);
        CHECK (sounds && shown && peak > 0.01 && ! alone.particles.empty());
        CHECK (c.shape < 0.4f || alone.tiles > 100);
        CHECK (! c.classic || alone.bands.size() > 1000);
        CHECK (alone.stats.displacedGrains == 0 && byThree.stats.displacedGrains == 0 && byThree.stats.lateNotes == 0);
        CHECK (alone.stats.droppedParticles == 0 && byOne.stats.droppedParticles == 0 && byThree.stats.droppedParticles == 0);
    }
}

// Mono behaviour: the reported latency, a new note releasing the one before (its tail keeps
// sounding), a third note fading the oldest tail, note-offs, and a late fill.
void testInstrumentBehaviour()
{
    const int sr = 48000;
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 6.0);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    gss::InstrumentSettings settings;
    settings.grains.shape = 0.2f;
    settings.grains.startSec = 2.0;
    gss::Instrument mono;
    mono.prepare (asset, layouts, nullptr, 256);
    mono.setSettings (settings);
    std::vector<float> l (static_cast<std::size_t> (sr), 0.0f), r (l.size(), 0.0f);
    auto renderTo = [&] (double seconds, std::size_t& at) {
        const auto end = static_cast<std::size_t> (seconds * sr);
        for (; at < end; at += 64)
            mono.render (l.data() + at, r.data() + at, static_cast<int> (std::min<std::size_t> (64, end - at)));
    };
    std::size_t at = 0;
    mono.noteOn (60, 0, 1.0f, 0);
    mono.noteOff (61, 100);  // another key: no effect
    renderTo (0.2, at);
    double before = 0.0, after = 0.0;
    for (std::size_t i = 0; i < 256; ++i)
        before = std::fmax (before, std::abs (static_cast<double> (l[i])));
    for (std::size_t i = 256; i < 4096; ++i)
        after = std::fmax (after, std::abs (static_cast<double> (l[i])));
    CHECK (before == 0.0 && after > 0.0);  // nothing before the latency
    CHECK (mono.soundingVoices() == 1 && mono.noteHeld());
    mono.noteOn (62, 2, 1.0f, 0);  // no note-off: the first note releases when this one starts
    renderTo (0.3, at);
    const int overlapping = mono.soundingVoices();
    mono.noteOn (64, 4, 1.0f, 0);  // a third: the first note's tail fades out
    renderTo (0.3 + 256.0 / sr + 0.02, at);
    const int afterThird = mono.soundingVoices();
    CHECK (mono.noteHeld());
    mono.noteOff (62, 0);  // a key no longer current: nothing changes
    renderTo (0.3 + 256.0 / sr + 0.03, at);
    CHECK (mono.noteHeld());
    {
        // A note-off queued for a note that a newer note-on supersedes first: the newer stays.
        gss::Instrument order;
        order.prepare (asset, layouts, nullptr, 256);
        order.setSettings (settings);
        std::vector<float> a (2048), b (2048);
        order.noteOn (60, 0, 1.0f, 0);
        order.render (a.data(), b.data(), 2048);
        order.noteOn (62, 2, 1.0f, 0);
        order.noteOff (60, 10);
        order.render (a.data(), b.data(), 2048);
        CHECK (order.noteHeld());
    }
    mono.noteOff (60, 0);  // (the first key let go too: no older key to go back to)
    mono.noteOff (64, 0);
    renderTo (0.3 + 256.0 / sr + 0.03 + 0.01, at);
    CHECK (! mono.noteHeld());
    renderTo (0.3 + 256.0 / sr + 0.03 + 0.55, at);
    std::printf ("  instrument: voices sounding with a tail %d, after a third note %d, after the note-off %d\n", overlapping,
                 afterThird, mono.soundingVoices());
    CHECK (overlapping == 2 && afterThird == 2 && mono.soundingVoices() == 0);

    // Velocity scales the output exactly; an event between block boundaries starts at its sample.
    {
        auto play = [&] (float velocity, int offset, std::vector<float>& out) {
            gss::Instrument i;
            i.prepare (asset, layouts, nullptr, 256);
            i.setSettings (settings);
            out.assign (static_cast<std::size_t> (sr / 5), 0.0f);
            std::vector<float> right (out.size());
            i.noteOn (60, 3, velocity, offset);
            for (std::size_t at = 0; at < out.size(); at += 64)
                i.render (out.data() + at, right.data() + at, static_cast<int> (std::min<std::size_t> (64, out.size() - at)));
        };
        std::vector<float> full, half, odd;
        play (1.0f, 0, full);
        play (0.5f, 0, half);
        play (1.0f, 37, odd);
        bool scaled = true;
        for (std::size_t i = 0; i < full.size(); ++i)
            scaled = scaled && half[i] == 0.5f * full[i];
        bool quietBefore = true;
        for (std::size_t i = 0; i < 37 + 256; ++i)
            quietBefore = quietBefore && odd[i] == 0.0f;
        // The same note 37 samples later (blocks fall differently: rounding only).
        double worst = 0.0, peak = 0.0;
        for (std::size_t i = 37; i < odd.size(); ++i)
        {
            worst = std::fmax (worst, std::abs (static_cast<double> (odd[i]) - full[i - 37]));
            peak = std::fmax (peak, std::abs (static_cast<double> (full[i - 37])));
        }
        std::printf ("  instrument: velocity 0.5 %s; an event at sample 37: %s before, then within %.1e of the same note (peak %.2f)\n",
                     scaled ? "halves the output exactly" : "DOES NOT HALVE", quietBefore ? "silent" : "NOT SILENT", worst / std::fmax (peak, 1e-30), peak);
        CHECK (scaled && quietBefore && peak > 0.01 && worst < 1e-4 * peak);
    }

    // Five note-ons in one block: the newest is the note (mono), none dropped.
    {
        gss::Instrument burst;
        burst.prepare (asset, layouts, nullptr, 256);
        burst.setSettings (settings);
        for (int k = 0; k < 5; ++k)
            burst.noteOn (70 + k, k, 1.0f, 10 * k);
        std::vector<float> a (2048), b (2048);
        burst.render (a.data(), b.data(), 2048);
        burst.noteOff (73, 0);  // not the newest: still held
        burst.render (a.data(), b.data(), 1024);
        const bool held = burst.noteHeld();
        for (int k = 0; k < 3; ++k)  // the older keys let go (else the newest's release goes back to one)
            burst.noteOff (70 + k, 0);
        burst.noteOff (74, 0);
        burst.render (a.data(), b.data(), 1024);
        CHECK (held && ! burst.noteHeld() && burst.stats().droppedNotes == 0);
    }

    // The newest key let go while an older one is held: back to the older (it starts again);
    // that one let go too: the end.
    {
        gss::Instrument back;
        back.prepare (asset, layouts, nullptr, 256);
        back.setSettings (settings);
        std::vector<float> a (2048), b (2048);
        back.noteOn (60, 0, 1.0f, 0);
        back.render (a.data(), b.data(), 2048);
        back.noteOn (64, 2, 1.0f, 0);
        back.render (a.data(), b.data(), 2048);
        const int notesBefore = back.stats().notes;
        back.noteOff (64, 0);
        back.render (a.data(), b.data(), 2048);
        const bool returned = back.noteHeld() && back.stats().notes == notesBefore + 1;
        back.noteOff (60, 0);
        back.render (a.data(), b.data(), 2048);
        std::printf ("  instrument: the newer key let go with the older held: %s; then that let go: %s\n", returned ? "back to the older" : "NOT BACK",
                     back.noteHeld() ? "STILL HELD" : "released");
        CHECK (returned && ! back.noteHeld());
    }

    // A release during the attack lasts the release time, from the level reached.
    {
        gss::InstrumentSettings slow = settings;
        slow.attackSec = 0.1;
        slow.releaseSec = 0.1;
        gss::Instrument early;
        early.prepare (asset, layouts, nullptr, 256);
        early.setSettings (slow);
        std::vector<float> a (1024), b (1024);
        early.noteOn (60, 0, 1.0f, 0);
        early.render (a.data(), b.data(), 256 + 480);  // 10 ms into the attack
        early.noteOn (62, 2, 1.0f, 0);                 // releases the first note (from 0.1)
        early.noteOff (60, 0);                         // (its key let go: nothing to go back to)
        early.render (a.data(), b.data(), 256);
        for (int k = 0; k < 6; ++k)  // 60 ms later
            early.render (a.data(), b.data(), 480);
        const int tailSounding = early.soundingVoices();
        for (int k = 0; k < 6; ++k)  // 120 ms after its release began
            early.render (a.data(), b.data(), 480);
        early.noteOff (62, 0);  // the same through a note-off, 0.1 s into the second note's attack
        early.render (a.data(), b.data(), 256);
        for (int k = 0; k < 6; ++k)
            early.render (a.data(), b.data(), 480);
        const int releasing = early.soundingVoices();
        for (int k = 0; k < 6; ++k)
            early.render (a.data(), b.data(), 480);
        CHECK (tailSounding == 2 && releasing == 1 && early.soundingVoices() == 0);
    }

    // A note so short that it ends before its fill: counted as missed.
    {
        gss::InstrumentSettings brief = settings;
        brief.releaseSec = 0.005;
        gss::Instrument missed;
        missed.prepare (asset, layouts, nullptr, 256);
        missed.setSettings (brief);
        missed.setFillDelayForTests (4800);
        std::vector<float> a (512), b (512);
        missed.noteOn (60, 0, 1.0f, 0);
        missed.render (a.data(), b.data(), 512);
        missed.noteOff (60, 0);
        for (int k = 0; k < 20; ++k)
            missed.render (a.data(), b.data(), 512);
        CHECK (missed.stats().missedNotes == 1 && missed.stats().lateNotes == 0 && missed.soundingVoices() == 0);
    }

    // Crossfade between the two parts: constant power, each alone outside 0.4..0.6.
    double worstPower = 0.0;
    for (int i = 0; i <= 100; ++i)
    {
        float t, s;
        gss::Instrument::crossfadeGains (0.01f * static_cast<float> (i), t, s);
        worstPower = std::fmax (worstPower, std::abs (static_cast<double> (t) * t + static_cast<double> (s) * s - 1.0));
    }
    float t3, s3, t5, s5, t7, s7;
    gss::Instrument::crossfadeGains (0.3f, t3, s3);
    gss::Instrument::crossfadeGains (0.5f, t5, s5);
    gss::Instrument::crossfadeGains (0.7f, t7, s7);
    CHECK (worstPower < 1e-6 && t3 == 1.0f && s3 == 0.0f && t7 == 0.0f && s7 == 1.0f && std::abs (t5 - s5) < 1e-6f);

    // A fill that comes late: the time-domain part is silent until it is done, then fades in.
    gss::Instrument late;
    late.prepare (asset, layouts, nullptr, 256);
    late.setSettings (settings);
    late.setFillDelayForTests (960);
    std::vector<float> a (static_cast<std::size_t> (sr / 4), 0.0f), b (a.size(), 0.0f);
    late.noteOn (60, 0, 1.0f, 0);
    for (std::size_t i = 0; i < a.size(); i += 64)
        late.render (a.data() + i, b.data() + i, static_cast<int> (std::min<std::size_t> (64, a.size() - i)));
    double silent = 0.0, sounding = 0.0;
    for (std::size_t i = 0; i < 256 + 960; ++i)
        silent = std::fmax (silent, std::abs (static_cast<double> (a[i])));
    for (std::size_t i = 256 + 960; i < a.size(); ++i)
        sounding = std::fmax (sounding, std::abs (static_cast<double> (a[i])));
    std::printf ("  instrument: fill 20 ms late: silent until then (peak %.1e), %d late note, %.1f ms\n", silent,
                 late.stats().lateNotes, late.stats().worstLateMs);
    CHECK (silent == 0.0 && sounding > 0.01 && late.stats().lateNotes == 1 && std::abs (late.stats().worstLateMs - 20.0) < 1.5);
    // It fades in over 10 ms: its first millisecond is far below what follows.
    double first = 0.0, later = 0.0;
    for (std::size_t i = 256 + 960; i < 256 + 960 + 48; ++i)
        first = std::fmax (first, std::abs (static_cast<double> (a[i])));
    for (std::size_t i = 256 + 960 + 960; i < 256 + 960 + 1920; ++i)
        later = std::fmax (later, std::abs (static_cast<double> (a[i])));
    CHECK (first < 0.3 * later);
}

// A plain-buffer grain source reads the same as a ring holding the buffer with silence around
// it, also for grains that run past either end (spray, octaves, reversed grains, a playhead
// running off the end), for float and half samples.
void testLinearGrainSource()
{
    const int sr = 48000, n = 30000;
    std::mt19937 rng (21);
    std::normal_distribution<float> gauss (0.0f, 0.2f);
    std::vector<float> x[2] = { std::vector<float> (n), std::vector<float> (n) };
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < n; ++i)
            x[c][static_cast<std::size_t> (i)] = gauss (rng) * (i % 4000 < 600 ? 1.0f : 0.05f);
    // The plain buffers sit between NaN guards: a read outside them would show in the output.
    const int lead = 16, trail = 32, guard = 64, ringSize = 1 << 17;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (const bool half : { false, true })
    {
        std::vector<float> plainF[2], ringF[2];
        std::vector<gss::dsp::half> plainH[2], ringH[2];
        for (int c = 0; c < 2; ++c)
        {
            plainF[c].assign (static_cast<std::size_t> (guard + lead + n + trail + guard), nan);
            std::fill (plainF[c].begin() + guard, plainF[c].end() - guard, 0.0f);
            ringF[c].assign (static_cast<std::size_t> (ringSize + 16), 0.0f);
            for (int i = 0; i < n; ++i)
            {
                // The same values in both (rounded to half precision for the half case).
                const float v = half ? gss::dsp::halfToFloat (gss::dsp::floatToHalf (x[c][static_cast<std::size_t> (i)])) : x[c][static_cast<std::size_t> (i)];
                plainF[c][static_cast<std::size_t> (guard + lead + i)] = v;
                ringF[c][static_cast<std::size_t> (i)] = v;
            }
            for (const auto* f : { &plainF[c], &ringF[c] })
            {
                auto& h = f == &plainF[c] ? plainH[c] : ringH[c];
                h.resize (f->size());
                for (std::size_t i = 0; i < f->size(); ++i)
                    h[i] = gss::dsp::floatToHalf ((*f)[i]);
            }
        }
        gss::GrainSource plain, ring;
        for (int c = 0; c < 2; ++c)
        {
            if (half)
            {
                plain.ring16[c] = plainH[c].data() + guard;
                ring.ring16[c] = ringH[c].data();
            }
            else
            {
                plain.ring[c] = plainF[c].data() + guard;
                ring.ring[c] = ringF[c].data();
            }
        }
        plain.mask = gss::GrainSource::linearMask;
        plain.origin = lead;
        plain.linearLength = lead + n + trail;
        ring.mask = static_cast<std::size_t> (ringSize - 1);
        ring.validFrom = -ringSize / 2 + 64;  // the silence around the samples, all of it valid
        ring.readyEnd = ringSize / 2 - 64;
        ring.wrapFrom = -(std::int64_t { 1 } << 40);
        gss::GrainSettings g;
        g.shape = 0.15f;
        g.startSec = -0.05;  // from before the start, through the samples, past their end
        g.speed = 1.3;
        g.spraySec = 0.08;
        g.overlap = 6.0f;
        g.octaveProbability = 0.3f;
        g.reverseProbability = 0.3f;
        const int count = static_cast<int> (0.75 * sr);
        // 0: plain, eight-wide; 1: plain, per sample; 2: the ring.
        std::vector<float> outs[3][2];
        int displaced[3] = {};
        for (int k = 0; k < 3; ++k)
        {
            gss::GrainEngine engine;
            engine.prepare (sr, 1);
            engine.setScalarForTests (k == 1);
            engine.start (g, 77, 1);
            outs[k][0].assign (static_cast<std::size_t> (count), 0.0f);
            outs[k][1].assign (static_cast<std::size_t> (count), 0.0f);
            for (int at = 0; at < count; at += 300)
                engine.render (k == 2 ? &ring : &plain, outs[k][0].data() + at, outs[k][1].data() + at, std::min (300, count - at));
            displaced[k] = engine.displacedGrains();
        }
        double worstRing = 0.0, worstScalar = 0.0, peak = 0.0, late = 0.0;
        bool finite = true;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < count; ++i)
            {
                const double a = outs[0][c][static_cast<std::size_t> (i)];
                finite = finite && std::isfinite (a) && std::isfinite (outs[1][c][static_cast<std::size_t> (i)]);
                worstRing = std::max (worstRing, std::abs (a - outs[2][c][static_cast<std::size_t> (i)]));
                worstScalar = std::max (worstScalar, std::abs (a - outs[1][c][static_cast<std::size_t> (i)]));
                peak = std::max (peak, std::abs (a));
                late += i >= sr / 50 ? a * a : 0.0;
            }
        std::printf ("  plain-buffer grain source (%s): within %.1e of a ring with silence around, per-sample within %.1e (peak %.2f),"
                     " %d / %d grains moved\n", half ? "half" : "float", worstRing, worstScalar, peak, displaced[0], displaced[2]);
        CHECK (finite);
        CHECK (worstRing < 1e-6 * peak && worstScalar < 1e-5 * peak && peak > 0.1);
        CHECK (displaced[0] == 0 && displaced[2] == 0);
        CHECK (late > 0.0);
    }
    // At speed 1 without spray every grain reads the same samples: each impulse comes out at one
    // output sample only, all along (where the running sum of start and onset crosses into
    // larger numbers too), wherever the playhead starts (on a whole sample, between two, or
    // where start x rate is a hair off a whole number).
    for (const double startSec : { 1.0, 1.0 + 0.3 / sr, 0.29, 0.57, 1.13, 2.01 })
    {
        std::vector<gss::dsp::half> buffer (static_cast<std::size_t> (3 * sr + 48), gss::dsp::floatToHalf (0.0f));
        for (int i = 0; i < 3 * sr; i += 997)
            buffer[static_cast<std::size_t> (16 + i)] = gss::dsp::floatToHalf (1.0f);
        gss::GrainSource impulse;
        impulse.ring16[0] = impulse.ring16[1] = buffer.data();
        impulse.mask = gss::GrainSource::linearMask;
        impulse.origin = 16;
        impulse.linearLength = static_cast<std::int64_t> (buffer.size());
        gss::GrainSettings g;
        g.startSec = startSec;
        g.spraySec = 0.0;
        g.overlap = 12.0f;
        gss::GrainEngine engine;
        engine.prepare (sr, 1);
        engine.start (g, 9, 1);
        const int count = static_cast<int> ((3.0 - startSec) * sr) - 2000;
        std::vector<float> l (static_cast<std::size_t> (count), 0.0f), r (l.size(), 0.0f);
        for (int at = 0; at < count; at += 512)
            engine.render (&impulse, l.data() + at, r.data() + at, std::min (512, count - at));
        int nonZero = 0, adjacent = 0;
        for (int i = 0; i < count; ++i)
            if (l[static_cast<std::size_t> (i)] != 0.0f)
            {
                ++nonZero;
                adjacent += i > 0 && l[static_cast<std::size_t> (i - 1)] != 0.0f ? 1 : 0;
            }
        const int impulses = count / 997;
        CHECK (adjacent == 0 && std::abs (nonZero - impulses) <= 1);
    }
    // Far outside the buffer: silent, nothing read.
    {
        std::vector<gss::dsp::half> buffer (64 + 48, gss::dsp::floatToHalf (0.0f));
        gss::GrainSource tiny;
        tiny.ring16[0] = tiny.ring16[1] = buffer.data();
        tiny.mask = gss::GrainSource::linearMask;
        tiny.origin = 16;
        tiny.linearLength = 64 + 48;
        gss::GrainSettings g;
        g.startSec = 1e9;
        gss::GrainEngine engine;
        engine.prepare (sr, 1);
        engine.start (g, 3, 1);
        std::vector<float> l (4096, 0.0f), r (4096, 0.0f);
        engine.render (&tiny, l.data(), r.data(), 4096);
        CHECK (std::all_of (l.begin(), l.end(), [] (float v) { return v == 0.0f; }) && engine.displacedGrains() == 0);
    }
}

// Steady partials plus a noise hit every 0.125 s (amplitudes varying), stereo; dark: the
// hits' noise low-passed (one pole, about 800 Hz).
void hitsSignal (int sr, double seconds, std::vector<float>& left, std::vector<float>& right, bool dark = false)
{
    const int n = static_cast<int> (seconds * sr);
    left.assign (static_cast<std::size_t> (n), 0.0f);
    right.assign (left.size(), 0.0f);
    std::mt19937 rng (31);
    std::uniform_real_distribution<float> uni (-1.0f, 1.0f);
    double darkL = 0.0, darkR = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const double t = static_cast<double> (i) / sr;
        const double phase = std::fmod (t, 0.125);
        const int hit = static_cast<int> (t / 0.125);
        const double amp = (0.5 + 0.4 * std::sin (hit * 1.7)) * std::exp (-phase / 0.01);
        const double tone = 0.1 * std::sin (6.283185307179586 * 196.0 * t) + 0.05 * std::sin (6.283185307179586 * 587.0 * t);
        double nl = uni (rng), nr = uni (rng);
        if (dark)
        {
            darkL = 0.9 * darkL + 0.44 * nl;
            darkR = 0.9 * darkR + 0.44 * nr;
            nl = darkL;
            nr = darkR;
        }
        left[static_cast<std::size_t> (i)] = static_cast<float> (tone + amp * nl);
        right[static_cast<std::size_t> (i)] = static_cast<float> (0.8 * tone + 0.7 * amp * nr);
    }
}

// The transient stream: with full protection its grains put the transient part back where it
// was at its own level (they add up coherently, the gain accounts for it); without protection
// the attacks scatter at the same mean level; in between (protection just under 100 %: no
// spray below half a millisecond; 84, 78.5 and 53.6 %: the attacks sprayed 0.61, 1.5 and
// 15 ms of the 0.15 s, (1 - protection)^3; the playhead a little off speed 1) the level holds
// too, for bright and dark transients; no transient part: silent.
void testTransientStream()
{
    const int sr = 48000;
    const int count = 8 * sr, start = sr;
    struct Case
    {
        float protect;
        gss::GrainEnvelope envelope;
        float volumeRandomDb;
        double speed;
        float balanceRandom = 0.0f;
    };
    const Case cases[] = { { 1.0f, gss::GrainEnvelope::smooth, 0.0f, 1.0 }, { 0.0f, gss::GrainEnvelope::smooth, 0.0f, 1.0 },
                           { 1.0f, gss::GrainEnvelope::percussive, 12.0f, 1.0 }, { 0.0f, gss::GrainEnvelope::trapezoid, 12.0f, 1.0 },
                           { 0.997f, gss::GrainEnvelope::smooth, 0.0f, 1.0 }, { 0.99f, gss::GrainEnvelope::smooth, 0.0f, 1.0 },
                           { 0.9f, gss::GrainEnvelope::smooth, 0.0f, 1.0 }, { 0.84f, gss::GrainEnvelope::smooth, 0.0f, 1.0 },
                           { 0.785f, gss::GrainEnvelope::smooth, 0.0f, 1.0 }, { 0.536f, gss::GrainEnvelope::smooth, 0.0f, 1.0 },
                           { 1.0f, gss::GrainEnvelope::smooth, 0.0f, 0.995 },
                           { 1.0f, gss::GrainEnvelope::smooth, 0.0f, 0.98 }, { 1.0f, gss::GrainEnvelope::smooth, 0.0f, 0.9 },
                           { 1.0f, gss::GrainEnvelope::smooth, 0.0f, 0.5 }, { 1.0f, gss::GrainEnvelope::smooth, 0.0f, 1.0, 1.0f } };
    double worstLevel = 0.0, worstSeed = 0.0;
    for (const bool dark : { false, true })
    {
        std::vector<float> left, right;
        hitsSignal (sr, 10.0, left, right, dark);
        const float* input[2] = { left.data(), right.data() };
        gss::AssetBuildOptions options = engineOptions();
        options.splitTransients = true;
        const gss::SlotAsset asset = gss::buildSlotAsset (input, 2, static_cast<int> (left.size()), sr, gss::Key { 9, gss::Mode::major }, options);
        for (const Case& k : cases)
        {
            // Four seeds: the level is right on average (one render's attacks vary with the grains).
            double ref = 0.0, got = 0.0, cross = 0.0, lowest = 1e9, highest = -1e9, factor = 0.0;
            for (std::uint64_t seed = 5; seed < 9; ++seed)
            {
                gss::TransientStream stream;
                stream.prepare (asset);
                CHECK (stream.active());
                gss::GrainSettings g;
                g.startSec = static_cast<double> (start) / sr;
                g.spraySec = 0.15;
                g.envelope = k.envelope;
                g.volumeRandomDb = k.volumeRandomDb;
                g.speed = k.speed;
                g.balanceRandom = k.balanceRandom;
                stream.start (g, k.protect, asset.numLayers, seed);
                factor = gss::TransientStream::powerFactor (stream.grains(), asset.transientSpectrum.data(),
                                                            static_cast<int> (asset.transientSpectrum.size()), static_cast<double> (sr) / 2048.0);
                std::vector<float> out[2] = { std::vector<float> (static_cast<std::size_t> (count)), std::vector<float> (static_cast<std::size_t> (count)) };
                for (int at = 0; at < count; at += 256)
                    stream.render (out[0].data() + at, out[1].data() + at, std::min (256, count - at));
                double r1 = 0.0, g1 = 0.0;
                for (int c = 0; c < 2; ++c)
                {
                    const gss::dsp::half* source = asset.transientChannel (c);
                    for (int i = 0; i < count; ++i)
                    {
                        // What the playhead passes over.
                        const double x = gss::dsp::halfToFloat (source[start + static_cast<int> (std::floor (k.speed * i))]);
                        const double o = out[c][static_cast<std::size_t> (i)];
                        r1 += x * x;
                        g1 += o * o;
                        cross += x * o;
                    }
                }
                ref += r1;
                got += g1;
                lowest = std::min (lowest, 10.0 * std::log10 (g1 / r1));
                highest = std::max (highest, 10.0 * std::log10 (g1 / r1));
            }
            const double levelDb = 10.0 * std::log10 (got / ref), correlation = cross / std::sqrt (got * ref);
            std::printf ("  transient stream (%s), protection %.1f %%, envelope %d, volume +-%.0f dB, speed %.3f, balance +-%.0f: level %+.2f dB"
                         " (seeds %+.2f .. %+.2f), correlation %.2f\n",
                         dark ? "dark" : "bright", k.protect * 100.0, static_cast<int> (k.envelope), static_cast<double> (k.volumeRandomDb), k.speed,
                         static_cast<double> (k.balanceRandom), levelDb, lowest, highest, correlation);
            worstLevel = std::max (worstLevel, std::abs (levelDb));
            worstSeed = std::max ({ worstSeed, std::abs (lowest), std::abs (highest) });
            if (k.speed == 1.0 && k.balanceRandom == 0.0f && (k.protect == 1.0f || k.protect == 0.0f))
            {
                CHECK (k.protect > 0.5f ? correlation > 0.8 : std::abs (correlation) < 0.1);
                // The level model's two ends: plain grains at overlap 12 add up coherently, sprayed ones not.
                if (k.envelope == gss::GrainEnvelope::smooth)
                    CHECK (std::abs (factor - (k.protect > 0.5f ? 0.375 + 12.0 * 0.25 : 0.375)) < 0.02);
            }
        }
    }
    std::printf ("  transient stream: level within %.2f dB of the transient part over four seeds, one seed within %.2f dB\n", worstLevel, worstSeed);
    CHECK (worstLevel < 0.5 && worstSeed < 1.5);

    std::vector<float> left, right;
    hitsSignal (sr, 10.0, left, right);
    const float* input[2] = { left.data(), right.data() };
    gss::AssetBuildOptions options = engineOptions();
    options.splitTransients = true;
    const gss::SlotAsset asset = gss::buildSlotAsset (input, 2, static_cast<int> (left.size()), sr, gss::Key { 9, gss::Mode::major }, options);
    // The shortest grains at the largest jitter: no grain is dropped for want of room (the
    // level stays the same as with the default length).
    {
        double levels[2];
        for (int extreme = 0; extreme < 2; ++extreme)
        {
            double got = 0.0, ref = 0.0;
            for (std::uint64_t seed = 5; seed < 9; ++seed)
            {
                gss::TransientStream stream;
                stream.prepare (asset);
                gss::GrainSettings g;
                g.startSec = static_cast<double> (start) / sr;
                g.spraySec = 0.15;
                g.lengthScale = extreme ? 0.25f : 1.0f;
                g.lengthJitter = extreme ? 0.9f : 0.2f;
                g.overlap = 4.0f;  // x 6 layers: 16 at a time (the most)
                stream.start (g, 0.0f, asset.numLayers, seed);
                std::vector<float> out[2] = { std::vector<float> (static_cast<std::size_t> (count)), std::vector<float> (static_cast<std::size_t> (count)) };
                for (int at = 0; at < count; at += 256)
                    stream.render (out[0].data() + at, out[1].data() + at, std::min (256, count - at));
                for (int i = 0; i < count; ++i)
                {
                    const double x = gss::dsp::halfToFloat (asset.transientChannel (0)[start + i]);
                    ref += x * x;
                    got += static_cast<double> (out[0][static_cast<std::size_t> (i)]) * out[0][static_cast<std::size_t> (i)];
                }
            }
            levels[extreme] = 10.0 * std::log10 (got / ref);
        }
        std::printf ("  transient stream, 16 grains at a time: level %+.2f dB, with the shortest, most jittered grains %+.2f dB\n", levels[0], levels[1]);
        CHECK (std::abs (levels[0]) < 0.5 && std::abs (levels[1]) < 0.5);
    }
    // No transient part: inactive and silent.
    {
        const gss::SlotAsset whole = gss::buildSlotAsset (input, 2, sr, sr, gss::Key { 9, gss::Mode::major }, engineOptions());
        gss::TransientStream stream;
        stream.prepare (whole);
        gss::GrainSettings g;
        stream.start (g, 1.0f, 6, 5);
        std::vector<float> l (1024, 0.0f), r (1024, 0.0f);
        stream.render (l.data(), r.data(), 1024);
        CHECK (! stream.active() && std::all_of (l.begin(), l.end(), [] (float v) { return v == 0.0f; }));
    }
}

// In the instrument the transient part sounds while a late time-domain part has not started,
// and where only the spectral tiles do.
void testInstrumentTransients()
{
    const int sr = 48000;
    // Single-sample clicks every 0.1 s over near silence: the transient part is almost all of it.
    std::vector<float> clicks (static_cast<std::size_t> (4 * sr), 0.0f);
    std::mt19937 rng (41);
    std::normal_distribution<float> gauss (0.0f, 1e-4f);
    for (std::size_t i = 0; i < clicks.size(); ++i)
        clicks[i] = gauss (rng) + (i % static_cast<std::size_t> (sr / 10) == 0 ? 0.8f : 0.0f);
    const float* input[2] = { clicks.data(), clicks.data() };
    gss::AssetBuildOptions options = engineOptions();
    options.splitTransients = true;
    const gss::SlotAsset asset = gss::buildSlotAsset (input, 2, static_cast<int> (clicks.size()), sr, gss::Key { 9, gss::Mode::major }, options);
    const gss::SlotAsset plain = gss::buildSlotAsset (input, 2, static_cast<int> (clicks.size()), sr, gss::Key { 9, gss::Mode::major }, engineOptions());
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    auto play = [&] (const gss::SlotAsset& a, float shape, int steps, int fillDelay, std::vector<float>& out) {
        gss::Instrument instrument;
        instrument.prepare (a, layouts, nullptr, 256);
        gss::InstrumentSettings s;
        s.grains.shape = shape;
        s.grains.startSec = 1.0 - 0.005;  // a click 5 ms into the note
        s.grains.spraySec = 0.1;
        s.attackSec = 0.001;
        instrument.setSettings (s);
        instrument.setOffline (fillDelay == 0);
        instrument.setFillDelayForTests (fillDelay);
        instrument.noteOn (60, steps, 1.0f, 0);
        const int count = sr / 2 + 256;
        out.assign (static_cast<std::size_t> (count), 0.0f);
        std::vector<float> right (out.size(), 0.0f);
        for (int at = 0; at < count; at += 128)
            instrument.render (out.data() + at, right.data() + at, std::min (128, count - at));
        return instrument.stats();
    };
    auto energy = [] (const std::vector<float>& v, std::size_t from, std::size_t to) {
        double e = 0.0;
        for (std::size_t i = from; i < std::min (to, v.size()); ++i)
            e += static_cast<double> (v[i]) * v[i];
        return e;
    };
    // (The transient part has no transposition: TransientStream takes no steps.)
    std::vector<float> up0;
    play (asset, 0.3f, 0, 0, up0);

    // A time-domain part 20 ms late: the click 5 ms in sounds anyway.
    std::vector<float> lateOut;
    const gss::Instrument::Stats late = play (asset, 0.3f, 0, sr / 50, lateOut);
    const double early = energy (lateOut, 256, 256 + sr / 50), onTime = energy (up0, 256, 256 + sr / 50);
    std::printf ("  instrument transients: with the time-domain part 20 ms late, the first 20 ms keep %.2f of their energy\n", early / onTime);
    CHECK (late.lateNotes == 1 && early > 0.8 * onTime);

    // Tiles only (shape 0.8): the clicks are there as well, sharp and at their times (the tiles
    // of the whole input smear them over their 0.4 s).
    std::vector<float> tiles, tilesPlain;
    play (asset, 0.8f, 0, 0, tiles);
    play (plain, 0.8f, 0, 0, tilesPlain);
    auto sharpness = [&] (const std::vector<float>& v) {
        double inside = 0.0, outside = 0.0;
        int nIn = 0, nOut = 0;
        for (int i = 256 + sr / 100; i < static_cast<int> (v.size()); ++i)
        {
            const int phase = (i - 256 - sr / 200 + sr / 20) % (sr / 10) - sr / 20;  // samples from the nearest click
            const double e = static_cast<double> (v[static_cast<std::size_t> (i)]) * v[static_cast<std::size_t> (i)];
            if (std::abs (phase) <= sr / 500)
            {
                inside += e;
                ++nIn;
            }
            else
            {
                outside += e;
                ++nOut;
            }
        }
        return (inside / nIn) / (outside / nOut + 1e-30);
    };
    const double sharp = sharpness (tiles), smeared = sharpness (tilesPlain), timeDomain = sharpness (up0);
    std::printf ("  instrument transients: power within 2 ms of the clicks over the rest: shape 0.8 %.0f x (tiles of the whole input %.1f x), shape 0.3 %.0f x\n",
                 sharp, smeared, timeDomain);
    CHECK (sharp > 20.0 && smeared < 3.0 && timeDomain > 20.0);

}

// The instrument's output power over the input's, over the source span the playhead passes
// (from 0.25 s into the note, both channels), for one note.
double instrumentLevelDb (const gss::SlotAsset& asset, const gss::TimeBandLayoutTable& layouts, const std::vector<float>& l,
                          const std::vector<float>& r, float shape, double spray, int steps, double start, double seconds, bool levels = true,
                          int part = 0, std::uint64_t seed = 0)
{
    const int sr = asset.sampleRate;
    gss::Instrument instrument;
    instrument.prepare (asset, layouts, nullptr, 256);
    instrument.setNoteCountForTests (seed);
    instrument.setLevelsForTests (levels);
    instrument.setPartsForTests (part != 2, part != 1);  // 1: time-domain only, 2: tiles only
    gss::InstrumentSettings s;
    s.grains.shape = shape;
    s.grains.startSec = start;
    s.grains.spraySec = spray;
    s.attackSec = 0.001;
    instrument.setSettings (s);
    instrument.setOffline (true);
    instrument.noteOn (60, steps, 1.0f, 0);
    const int count = static_cast<int> (seconds * sr) + 256;
    std::vector<float> outL (static_cast<std::size_t> (count), 0.0f), outR (outL.size(), 0.0f);
    for (int at = 0; at < count; at += 256)
        instrument.render (outL.data() + at, outR.data() + at, std::min (256, count - at));
    double got = 0.0, source = 0.0;
    for (int i = sr / 4; i < static_cast<int> (seconds * sr); ++i)
    {
        const auto o = static_cast<std::size_t> (i + 256), si = static_cast<std::size_t> (start * sr) + static_cast<std::size_t> (i);
        got += static_cast<double> (outL[o]) * outL[o] + static_cast<double> (outR[o]) * outR[o];
        source += static_cast<double> (l[si]) * l[si] + static_cast<double> (r[si]) * r[si];
    }
    return 10.0 * std::log10 (got / source);
}

// K9: the instrument plays at the source's level, from expected powers: the asset's level
// tables (the layers' powers add up to less than the frames'), the grains' expected power
// (apart in power, alike in amplitude, across overlapping sub-bands too), the tiles keeping the
// layers' powers and making up their overlap-add's loss; over the crossfade 0.4..0.6 within
// 1.5 dB (the K9 pass line); with the transients apart, the whole note too.
void testLevels()
{
    const int sr = 48000;
    gss::TimeBandLayoutTable layouts;
    // The level tables: one layer holds every frame's energy; more share less.
    {
        std::vector<float> l, r;
        hitsSignal (sr, 4.0, l, r);
        const float* in[2] = { l.data(), r.data() };
        const gss::SlotAsset one = gss::buildSlotAsset (in, 2, static_cast<int> (l.size()), sr, gss::Key { 9, gss::Mode::major }, engineOptions (1));
        double worst = 0.0;
        for (int m = 0; m < one.numFrames; ++m)
            worst = std::max (worst, std::abs (static_cast<double> (one.layerEnergy[static_cast<std::size_t> (m)]) - one.frameEnergy[static_cast<std::size_t> (m)])
                                         / std::max (1e-9, static_cast<double> (one.frameEnergy[static_cast<std::size_t> (m)])));
        CHECK (worst < 1e-5);
        gss::LayerShareTable oneTable;
        oneTable.build (one);
        CHECK (std::abs (oneTable.share (2.0, 0.25, false) - 1.0) < 1e-5);
        // Moved: only the pitched / unpitched mix of each cell counts against it.
        double mixed = 0.0, all = 0.0;
        for (int m = 0; m < one.numFrames; ++m)
        {
            mixed += one.movedEnergy[static_cast<std::size_t> (m)];
            all += one.frameEnergy[static_cast<std::size_t> (m)];
        }
        CHECK (mixed < all && mixed > 0.5 * all);
        gss::AssetBuildOptions options;
        options.splitTransients = false;
        options.nmfIterations = 60;
        const gss::SlotAsset six = gss::buildSlotAsset (in, 2, static_cast<int> (l.size()), sr, gss::Key { 9, gss::Mode::major }, options);
        // Frame 40 again from the planes: |X| / sum W H stored, so a layer's share is mag W H.
        const int m = 40, k = six.numLayers;
        double frame = 0.0, layers = 0.0;
        for (int c = 0; c < 2; ++c)
            for (int b = 0; b < six.numBins; ++b)
            {
                double sum = 0.0, squares = 0.0;
                for (int j = 0; j < k; ++j)
                {
                    const double wh = static_cast<double> (six.W[static_cast<std::size_t> (b * k + j)]) * six.H[static_cast<std::size_t> (j * six.numFrames + m)];
                    sum += wh;
                    squares += wh * wh;
                }
                const double mag = gss::dsp::halfToFloat (six.magnitudeFrame (c, m)[b]);
                frame += mag * mag * sum * sum;
                layers += mag * mag * squares;
            }
        double fromTable = 0.0;
        for (int j = 0; j < k; ++j)
            fromTable += six.layerEnergy[static_cast<std::size_t> (j * six.numFrames + m)];
        gss::LayerShareTable table;
        table.build (six);
        const double share = table.share (2.0, 0.25, false), moved = table.share (2.0, 0.25, true);
        // The same window summed directly (frames around 2 s +- 0.25 s).
        const double fps = static_cast<double> (sr) / six.hop;
        double e = 0.0, h = 0.0;
        for (int f = static_cast<int> (std::floor ((2.0 - 0.25) * fps)); f <= static_cast<int> (std::ceil ((2.0 + 0.25) * fps)); ++f)
        {
            e += six.frameEnergy[static_cast<std::size_t> (f)];
            for (int j = 0; j < k; ++j)
                h += six.layerEnergy[static_cast<std::size_t> (j * six.numFrames + f)];
        }
        std::printf ("  level tables: frame 40 within %.1e (layers %.1e), the layers' share around 2 s %.2f (%.2f once moved)\n",
                     std::abs (frame / six.frameEnergy[static_cast<std::size_t> (m)] - 1.0), std::abs (layers / fromTable - 1.0), share, moved);
        CHECK (std::abs (frame / six.frameEnergy[static_cast<std::size_t> (m)] - 1.0) < 3e-3 && std::abs (layers / fromTable - 1.0) < 3e-3);
        CHECK (std::abs (share - h / e) < 1e-6);
        CHECK (share > 0.2 && share < 0.99 && moved <= share);
        // Outside the sample: its first / last frames; nonsense: 1; a huge window: the whole sample.
        CHECK (std::abs (table.share (-5.0, 0.1, false) - table.share (0.0, 0.0, false)) < 1e-9);
        CHECK (std::abs (table.share (500.0, 0.1, false) - table.share (six.numFrames / fps, 0.0, false)) < 1e-9);
        CHECK (table.share (std::numeric_limits<double>::quiet_NaN(), 0.1, false) == 1.0);
        CHECK (std::abs (table.share (2.0, 1e9, false) - table.share (2.0, 100.0, false)) < 1e-12);
        // The mean spectrum's bins: a 1 kHz tone peaks in the bin of 1 kHz (sr / 2048 per bin).
        {
            const auto tone = sine (1000.0, sr, 2 * sr, 0.3f);
            const float* toneIn[2] = { tone.data(), tone.data() };
            const gss::SlotAsset t = gss::buildSlotAsset (toneIn, 2, 2 * sr, sr, gss::Key { 9, gss::Mode::major }, engineOptions());
            const auto peak = std::max_element (t.restSpectrum.begin(), t.restSpectrum.end()) - t.restSpectrum.begin();
            CHECK (peak == std::lround (1000.0 * gss::SlotAsset::transientSpectrumSize / sr));
        }
        gss::SlotAsset small = six;
        small.fftSize = 1024;
        small.numBins = 513;
        CHECK (gss::validateSlotAsset (small) == "FFT size or bin count");
    }

    // Levels against the source, two materials: the expected level, so averaged over four notes
    // (seeds and starts); one note's level varies with its grains and tiles (by about +-1 dB,
    // and over the crossfade the two parts' versions of a steady tone meet in a random phase).
    struct Run
    {
        float shape;
        double spray;
        int steps;
    };
    const Run runs[] = { { 0.0f, 0.15, 0 }, { 0.2f, 0.15, 0 }, { 0.4f, 0.15, 0 }, { 0.45f, 0.15, 0 }, { 0.5f, 0.15, 0 }, { 0.55f, 0.15, 0 },
                         { 0.6f, 0.15, 0 }, { 0.8f, 0.15, 0 }, { 1.0f, 0.15, 0 }, { 0.0f, 0.0, 0 }, { 0.3f, 0.0, 0 }, { 0.5f, 0.0, 0 },
                         { 1.0f, 0.0, 0 }, { 0.5f, 0.15, 2 }, { 0.0f, 0.003, 0 }, { 0.3f, 0.003, 0 } };
    for (int material = 0; material < 2; ++material)
    {
        std::vector<float> l, r;
        if (material == 0)
            hitsSignal (sr, 6.0, l, r);
        else
        {
            arpeggioSignal (sr, 6.0, l, r);
            std::mt19937 rng (5);
            std::normal_distribution<float> gauss (0.0f, 0.05f);
            for (std::size_t i = 0; i < l.size(); ++i)
            {
                l[i] += gauss (rng);
                r[i] += gauss (rng);
            }
        }
        const float* in[2] = { l.data(), r.data() };
        gss::AssetBuildOptions options;
        options.splitTransients = false;
        options.nmfIterations = 60;
        const gss::SlotAsset a = gss::buildSlotAsset (in, 2, static_cast<int> (l.size()), sr, gss::Key { 9, gss::Mode::major }, options);
        if (layouts.size() == 0)
            layouts.build (sr, a.fftSize, gss::timeBandSemitones (0.6f));
        double worst = 0.0, worstCross = 0.0, spread = 0.0, worstAlike = 0.0;
        std::string line;
        for (const Run& run : runs)
        {
            double db = 0.0, lo = 1e9, hi = -1e9;
            for (std::uint64_t note = 0; note < 4; ++note)
            {
                // Starts 0.37 s apart: the steady tones' phases differ from note to note.
                const double one = instrumentLevelDb (a, layouts, l, r, run.shape, run.spray, run.steps, 1.5 + 0.37 * static_cast<double> (note), 1.5,
                                                      true, 0, note * 7);
                db += one / 4.0;
                lo = std::min (lo, one);
                hi = std::max (hi, one);
            }
            char item[64];
            std::snprintf (item, sizeof item, " %.2f%s%s %+.1f;", static_cast<double> (run.shape),
                           run.spray == 0.0 ? " still" : run.spray < 0.01 ? " 3ms" : "", run.steps != 0 ? " +2" : "", db);
            line += item;
            worst = std::max (worst, std::abs (db));
            spread = std::max ({ spread, std::abs (lo), std::abs (hi) });
            const bool crossfade = run.shape >= 0.4f && run.shape <= 0.6f;
            if (crossfade)
                worstCross = std::max (worstCross, std::abs (db));
            // (Over the crossfade both parts play the same moment since the tiles read half
            // their window ahead: reading alike they partly add in step, which the crossfade's
            // constant power does not model; that is worstCross's to bound.)
            if (run.spray < 0.01 && ! crossfade)
                worstAlike = std::max (worstAlike, std::abs (db));
        }
        // Without the level gains, for comparison.
        const double before = instrumentLevelDb (a, layouts, l, r, 0.0f, 0.15, 0, 1.5, 1.5, false);
        std::printf ("  K9 levels (%s), dB against the source over four notes:%s\n    worst %.2f dB, crossfade %.2f dB, one note within %.1f dB"
                     " (without the level gains, shape 0: %+.1f dB)\n",
                     material == 0 ? "tones + hits" : "arpeggio + noise", line.c_str(), worst, worstCross, spread, before);
        CHECK (worstCross < 1.5);
        CHECK (worst < 1.0);
        CHECK (spread < 3.0);
        CHECK (before < -3.0);
        // Grains reading alike (no or little spray, outside the crossfade): the steady material
        // closely (the model's coherent part: the spectrum, the sub-bands' overlap).
        std::printf ("    reading alike (spray 0 / 3 ms, outside the crossfade): within %.2f dB\n", worstAlike);
        if (material == 0)
            CHECK (worstAlike < 0.5);
    }

    // The share in use: the moved one once keys or snapping move the pitched shares, the plain
    // one when nothing moves.
    {
        std::vector<float> l, r;
        hitsSignal (sr, 6.0, l, r);
        const float* in[2] = { l.data(), r.data() };
        gss::AssetBuildOptions options;
        options.splitTransients = false;
        options.nmfIterations = 60;
        const gss::SlotAsset a = gss::buildSlotAsset (in, 2, static_cast<int> (l.size()), sr, gss::Key { 9, gss::Mode::major }, options);
        gss::LayerShareTable table;
        table.build (a);
        // Where the two differ most (the noise hits leave cells partly pitched).
        double at = 1.0, gap = -1.0;
        for (double t = 1.0; t < 5.0; t += 0.0625)
            if (table.share (t, 0.25, false) - table.share (t, 0.25, true) > gap)
            {
                gap = table.share (t, 0.25, false) - table.share (t, 0.25, true);
                at = t;
            }
        const double plain = table.share (at, 0.25, false), moved = table.share (at, 0.25, true);
        float levels[2] = {};
        for (int k = 0; k < 2; ++k)
        {
            gss::Instrument instrument;
            instrument.prepare (a, layouts, nullptr, 0);
            gss::InstrumentSettings settings;
            settings.grains.shape = 0.8f;
            settings.grains.startSec = at;
            settings.grains.spraySec = 0.15;
            settings.snapStrength = k == 0 ? 0.0f : 1.0f;
            instrument.setSettings (settings);
            instrument.setOffline (true);
            instrument.noteOn (60, k == 0 ? 0 : 2, 1.0f, 0);
            float left = 0.0f, right = 0.0f;
            instrument.render (&left, &right, 1);
            levels[k] = instrument.tilesLevelForTests();
        }
        std::printf ("  K9 share in use: %.3f unmoved, %.3f moved; the tiles' gains %.3f / %.3f\n", plain, moved, static_cast<double> (levels[0]),
                     static_cast<double> (levels[1]));
        CHECK (moved < plain - 0.002);  // small on synthetic material (0.5 dB on the real sample): told apart at 1e-4 below
        CHECK (std::abs (levels[0] - 1.0 / std::sqrt (plain)) < 1e-4 && std::abs (levels[1] - 1.0 / std::sqrt (moved)) < 1e-4);
    }

    // A tone in noise of its own level around it (cells partly pitched, partly not): with the
    // keys moving the pitched shares apart, still at the source's level (the moved table).
    {
        std::vector<float> l (static_cast<std::size_t> (6 * sr)), r (l.size());
        std::uint32_t state = 11;
        double lowL = 0.0, lowR = 0.0;
        for (std::size_t i = 0; i < l.size(); ++i)
        {
            const double t = static_cast<double> (i) / sr;
            auto noise = [&state] { state = 1664525u * state + 1013904223u; return state / 4294967296.0 * 2.0 - 1.0; };
            lowL = 0.95 * lowL + 0.3 * noise();  // noise low-passed around the tone
            lowR = 0.95 * lowR + 0.3 * noise();
            const double tone = 0.2 * std::sin (6.283185307179586 * 440.0 * t) + 0.1 * std::sin (6.283185307179586 * 880.0 * t);
            l[i] = static_cast<float> (tone + 0.3 * lowL);
            r[i] = static_cast<float> (0.9 * tone + 0.3 * lowR);
        }
        const float* in[2] = { l.data(), r.data() };
        gss::AssetBuildOptions options;
        options.splitTransients = false;
        options.nmfIterations = 60;
        const gss::SlotAsset a = gss::buildSlotAsset (in, 2, static_cast<int> (l.size()), sr, gss::Key { 9, gss::Mode::major }, options);
        gss::LayerShareTable table;
        table.build (a);
        std::string line;
        double worst = 0.0;
        for (const float shape : { 0.0f, 0.5f, 1.0f })
            for (const int steps : { 0, 2 })
            {
                double db = 0.0;
                for (std::uint64_t note = 0; note < 4; ++note)
                    db += instrumentLevelDb (a, layouts, l, r, shape, 0.15, steps, 1.5 + 0.37 * static_cast<double> (note), 1.5, true, 0, note * 7) / 4.0;
                char item[48];
                std::snprintf (item, sizeof item, " %.1f%s %+.1f;", static_cast<double> (shape), steps != 0 ? " +2" : "", db);
                line += item;
                worst = std::max (worst, std::abs (db));
            }
        std::printf ("  K9 levels, tone in noise (the moved share %.2f against %.2f):%s\n", table.share (2.0, 0.25, true), table.share (2.0, 0.25, false),
                     line.c_str());
        CHECK (worst < 1.0);
        CHECK (table.share (2.0, 0.25, true) <= table.share (2.0, 0.25, false));
    }

    // With the transients apart (the default build): the whole note, transients and the rest.
    {
        std::vector<float> l, r;
        hitsSignal (sr, 6.0, l, r);
        const float* in[2] = { l.data(), r.data() };
        gss::AssetBuildOptions options;
        options.nmfIterations = 60;
        const gss::SlotAsset a = gss::buildSlotAsset (in, 2, static_cast<int> (l.size()), sr, gss::Key { 9, gss::Mode::major }, options);
        double worst = 0.0;
        std::string line;
        for (const float shape : { 0.0f, 0.3f, 0.5f, 0.8f })
        {
            double db = 0.0;
            for (std::uint64_t note = 0; note < 4; ++note)
                db += instrumentLevelDb (a, layouts, l, r, shape, 0.15, 0, 1.5 + 0.37 * static_cast<double> (note), 1.5, true, 0, note * 7) / 4.0;
            char item[48];
            std::snprintf (item, sizeof item, " %.1f %+.1f;", static_cast<double> (shape), db);
            line += item;
            worst = std::max (worst, std::abs (db));
        }
        std::printf ("  K9 levels with the transients apart (tones + hits), dB against the input:%s\n", line.c_str());
        CHECK (worst < 1.5);
    }

    // The tiles' make-up for their overlap-add: noisy material at shape 1 loses about 2 dB
    // without it; the gain stays within 1 .. 2 and comes in gradually.
    {
        std::vector<float> l, r;
        hitsSignal (sr, 6.0, l, r);
        const float* in[2] = { l.data(), r.data() };
        gss::AssetBuildOptions options;
        options.splitTransients = false;
        options.nmfIterations = 60;
        const gss::SlotAsset a = gss::buildSlotAsset (in, 2, static_cast<int> (l.size()), sr, gss::Key { 9, gss::Mode::major }, options);
        double levels[2];
        float firstGain = 0.0f, lastGain = 0.0f;
        for (int makeUp = 0; makeUp < 2; ++makeUp)
        {
            gss::TileEngine tiles;
            tiles.prepare (a, a.numLayers);
            tiles.setSynthesisMakeUp (makeUp != 0);
            gss::TileSettings t;
            t.shape = 1.0f;
            t.startSec = 1.5;
            t.numLayers = a.numLayers;
            tiles.start (t, 77);
            std::vector<float> outL (static_cast<std::size_t> (a.hop)), outR (outL.size());
            double spectral = 0.0, timePower = 0.0;
            const int frames = static_cast<int> (3.0 * sr / a.hop);
            for (int m = 0; m < frames; ++m)
            {
                std::fill (outL.begin(), outL.end(), 0.0f);
                std::fill (outR.begin(), outR.end(), 0.0f);
                tiles.renderFrame (outL.data(), outR.data());
                if (makeUp != 0 && m == 6)
                    firstGain = tiles.synthesisGain();
                if (m < frames / 3)
                    continue;
                for (int c = 0; c < 2; ++c)
                    for (int b = 0; b < a.numBins; ++b)
                        spectral += tiles.framePower (c)[b];
                for (int i = 0; i < a.hop; ++i)
                    timePower += static_cast<double> (outL[static_cast<std::size_t> (i)]) * outL[static_cast<std::size_t> (i)]
                               + static_cast<double> (outR[static_cast<std::size_t> (i)]) * outR[static_cast<std::size_t> (i)];
            }
            lastGain = tiles.synthesisGain();
            // Against the power its frames should give (a hop holds 2 hop / (0.375 N^2) of a frame's).
            levels[makeUp] = 10.0 * std::log10 (timePower / (spectral * 2.0 * a.hop / (0.375 * a.fftSize * a.fftSize)));
        }
        std::printf ("  tiles at shape 1, noisy material: overlap-add %+.2f dB, with the make-up %+.2f dB (gain %.2f after 6 frames, %.2f at the end)\n",
                     levels[0], levels[1], static_cast<double> (firstGain), static_cast<double> (lastGain));
        CHECK (levels[0] < -1.0 && std::abs (levels[1]) < 0.5);
        CHECK (firstGain > 1.0f && firstGain < lastGain && lastGain <= 2.0f);
    }

    // The make-up on steady tones: settles without overshooting.
    {
        const auto tone = mix (sine (330.0, sr, 6 * sr, 0.3f), sine (990.0, sr, 6 * sr, 0.1f));
        const float* in[2] = { tone.data(), tone.data() };
        const gss::SlotAsset a = gss::buildSlotAsset (in, 2, static_cast<int> (tone.size()), sr, gss::Key { 9, gss::Mode::major }, engineOptions());
        gss::TileEngine tiles;
        tiles.prepare (a, a.numLayers);
        gss::TileSettings t;
        t.shape = 1.0f;
        t.startSec = 1.5;
        t.numLayers = a.numLayers;
        tiles.start (t, 77);
        std::vector<float> outL (static_cast<std::size_t> (a.hop)), outR (outL.size());
        float highest = 0.0f;
        for (int m = 0; m < static_cast<int> (3.0 * sr / a.hop); ++m)
        {
            tiles.renderFrame (outL.data(), outR.data());
            highest = std::max (highest, tiles.synthesisGain());
        }
        std::printf ("  tiles on steady tones: make-up gain at most %.2f, at the end %.2f\n", static_cast<double> (highest),
                     static_cast<double> (tiles.synthesisGain()));
        CHECK (highest < tiles.synthesisGain() * 1.12f);  // settles without overshooting (pure tones lose about 1.7 dB too)
    }
    // A source that starts loud after silence mid-note: no overshoot; and short notes (0.45 s,
    // one after another in the same voice) get the make-up from their start.
    {
        std::vector<float> l, r;
        hitsSignal (sr, 8.0, l, r);
        for (int i = 0; i < 3 * sr; ++i)  // silent until 3 s
            l[static_cast<std::size_t> (i)] = r[static_cast<std::size_t> (i)] = 0.0f;
        const float* in[2] = { l.data(), r.data() };
        gss::AssetBuildOptions options;
        options.splitTransients = false;
        options.nmfIterations = 60;
        const gss::SlotAsset a = gss::buildSlotAsset (in, 2, static_cast<int> (l.size()), sr, gss::Key { 9, gss::Mode::major }, options);
        gss::TileEngine tiles;
        tiles.prepare (a, a.numLayers);
        gss::TileSettings t;
        t.shape = 1.0f;
        t.startSec = 2.0;  // the sound comes in 1 s into the note
        t.spraySec = 0.0;
        t.numLayers = a.numLayers;
        tiles.start (t, 77);
        std::vector<float> outL (static_cast<std::size_t> (a.hop)), outR (outL.size());
        // Output against the power the frames should give, just after the sound comes in (0.3 s)
        // and once settled (1..2 s later).
        double early[2] = {}, late[2] = {};
        const int frames = static_cast<int> (4.0 * sr / a.hop), rise = static_cast<int> (1.0 * sr / a.hop);
        for (int m = 0; m < frames; ++m)
        {
            std::fill (outL.begin(), outL.end(), 0.0f);
            std::fill (outR.begin(), outR.end(), 0.0f);
            tiles.renderFrame (outL.data(), outR.data());
            double spectral = 0.0, out = 0.0;
            for (int c = 0; c < 2; ++c)
                for (int b = 0; b < a.numBins; ++b)
                    spectral += tiles.framePower (c)[b];
            for (int i = 0; i < a.hop; ++i)
                out += static_cast<double> (outL[static_cast<std::size_t> (i)]) * outL[static_cast<std::size_t> (i)]
                     + static_cast<double> (outR[static_cast<std::size_t> (i)]) * outR[static_cast<std::size_t> (i)];
            double* window = m >= rise && m < rise + static_cast<int> (0.3 * sr / a.hop) ? early
                           : m >= rise + static_cast<int> (1.0 * sr / a.hop) && m < rise + static_cast<int> (2.0 * sr / a.hop) ? late : nullptr;
            if (window != nullptr)
            {
                window[0] += out;
                window[1] += spectral * 2.0 * a.hop / (0.375 * a.fftSize * a.fftSize);
            }
        }
        const double earlyDb = 10.0 * std::log10 (early[0] / early[1]), lateDb = 10.0 * std::log10 (late[0] / late[1]);
        std::printf ("  tiles, sound coming in mid-note: %+.2f dB against the frames' power in its first 0.3 s, %+.2f dB once settled (gain %.2f)\n",
                     earlyDb, lateDb, static_cast<double> (tiles.synthesisGain()));
        CHECK (std::abs (lateDb) < 0.75 && earlyDb < lateDb + 1.5);  // never louder when it comes in (its first frames come out low: phases from silence)
        // Short notes from the default asset of this material (transients and all).
        double db = 0.0;
        for (std::uint64_t note = 0; note < 4; ++note)
        {
            gss::Instrument instrument;
            instrument.prepare (a, layouts, nullptr, 256);
            gss::InstrumentSettings s;
            s.grains.shape = 1.0f;
            s.grains.startSec = 4.0 + 0.37 * static_cast<double> (note);
            s.attackSec = 0.001;
            instrument.setSettings (s);
            instrument.setOffline (true);
            instrument.setNoteCountForTests (note * 7);
            const int noteLength = static_cast<int> (0.45 * sr), count = 6 * noteLength + 256;
            std::vector<float> oL (static_cast<std::size_t> (count), 0.0f), oR (oL.size(), 0.0f);
            for (int n = 0; n < 6; ++n)
                for (int at = n * noteLength; at < (n + 1) * noteLength; at += 256)
                {
                    if (at == n * noteLength)
                        instrument.noteOn (60 + n, 0, 1.0f, 0);
                    instrument.render (oL.data() + at, oR.data() + at, std::min (256, (n + 1) * noteLength - at));
                }
            // Notes 2..6 (their voices have played before), against the source each note passes.
            double got = 0.0, source = 0.0;
            for (int n = 1; n < 6; ++n)
                for (int i = 256 + n * noteLength + noteLength / 10; i < 256 + (n + 1) * noteLength - noteLength / 10; ++i)
                {
                    got += static_cast<double> (oL[static_cast<std::size_t> (i)]) * oL[static_cast<std::size_t> (i)]
                         + static_cast<double> (oR[static_cast<std::size_t> (i)]) * oR[static_cast<std::size_t> (i)];
                    const auto si = static_cast<std::size_t> (s.grains.startSec * sr) + static_cast<std::size_t> (i - 256 - n * noteLength);
                    source += static_cast<double> (l[si]) * l[si] + static_cast<double> (r[si]) * r[si];
                }
            db += 10.0 * std::log10 (got / source) / 4.0;
        }
        std::printf ("  short notes (0.45 s) at shape 1, noisy material: %+.2f dB against the source\n", db);
        CHECK (std::abs (db) < 1.0);
    }

    // Level gains do not depend on the block size.
    {
        std::vector<float> l, r;
        hitsSignal (sr, 4.0, l, r);
        const float* in[2] = { l.data(), r.data() };
        const gss::SlotAsset a = gss::buildSlotAsset (in, 2, static_cast<int> (l.size()), sr, gss::Key { 9, gss::Mode::major }, engineOptions());
        std::vector<float> outs[2];
        for (int k = 0; k < 2; ++k)
        {
            gss::Instrument instrument;
            instrument.prepare (a, layouts, nullptr, 256);
            gss::InstrumentSettings s;
            s.grains.shape = 0.5f;
            s.grains.startSec = 1.0;
            s.grains.speed = 1.7;  // the playhead moves through the tables
            instrument.setSettings (s);
            instrument.setOffline (true);
            instrument.noteOn (60, 0, 1.0f, 0);
            const int count = sr;
            outs[k].assign (static_cast<std::size_t> (count), 0.0f);
            std::vector<float> right (outs[k].size(), 0.0f);
            const int block = k == 0 ? 64 : 333;
            for (int at = 0; at < count; at += block)
                instrument.render (outs[k].data() + at, right.data() + at, std::min (block, count - at));
        }
        double worst = 0.0, peak = 0.0;
        for (std::size_t i = 0; i < outs[0].size(); ++i)
        {
            worst = std::max (worst, static_cast<double> (std::abs (outs[0][i] - outs[1][i])));
            peak = std::max (peak, static_cast<double> (std::abs (outs[0][i])));
        }
        CHECK (worst < 1e-5 * peak && peak > 0.01);
    }
}

// All notes off releases whatever note sounds or is due (its tail plays out); reset silences
// at once; the instrument plays on afterwards.
void testInstrumentAllOffReset()
{
    const int sr = 48000;
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 4.0);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    gss::InstrumentSettings settings;
    settings.grains.shape = 0.3f;
    settings.grains.startSec = 1.0;
    settings.releaseSec = 0.1;
    gss::Instrument mono;
    mono.prepare (asset, layouts, nullptr, 256);
    mono.setSettings (settings);
    mono.setOffline (true);
    std::vector<float> l (static_cast<std::size_t> (sr), 0.0f), r (l.size(), 0.0f);
    auto peakOf = [&] (std::size_t from, std::size_t to) {
        double peak = 0.0;
        for (std::size_t i = from; i < to; ++i)
            peak = std::max (peak, static_cast<double> (std::abs (l[i])));
        return peak;
    };
    // A note, then all notes off 0.2 s in: sound before, silence once its release is over.
    mono.noteOn (60, 0, 1.0f, 0);
    mono.render (l.data(), r.data(), sr / 5);
    mono.allNotesOff (0);
    mono.render (l.data() + sr / 5, r.data() + sr / 5, sr / 5);
    CHECK (peakOf (static_cast<std::size_t> (sr / 20), static_cast<std::size_t> (sr / 5)) > 0.01);
    CHECK (peakOf (static_cast<std::size_t> (sr / 5 + 256 + sr / 10 + 64), static_cast<std::size_t> (2 * sr / 5)) == 0.0);
    CHECK (! mono.noteHeld() && mono.soundingVoices() == 0);
    // A note due within the latency is released too.
    mono.noteOn (62, 2, 1.0f, 0);
    mono.allNotesOff (10);
    mono.render (l.data(), r.data(), sr / 2);
    CHECK (peakOf (static_cast<std::size_t> (256 + sr / 10 + 64), static_cast<std::size_t> (sr / 2)) == 0.0);
    // Reset: silent from the next sample, and new notes play.
    mono.noteOn (64, 4, 1.0f, 0);
    mono.render (l.data(), r.data(), sr / 5);
    mono.reset();
    mono.render (l.data(), r.data(), sr / 10);
    CHECK (peakOf (0, static_cast<std::size_t> (sr / 10)) == 0.0 && mono.soundingVoices() == 0);
    mono.noteOn (65, 3, 1.0f, 0);
    mono.render (l.data(), r.data(), sr / 5);
    CHECK (peakOf (static_cast<std::size_t> (sr / 20), static_cast<std::size_t> (sr / 5)) > 0.01);
    std::printf ("  instrument: all notes off and reset leave silence, then play on\n");
}

// The analysis stops soon after its cancel flag is set (the plug-in closing), throwing
// AnalysisCancelled; unset, it runs through.
// Cancelling stops the analysis soon wherever it is (the build checks between its stages, NMF
// every iteration, the transient split between its passes); a build afterwards is unaffected.
void testAnalysisCancel()
{
    using Clock = std::chrono::steady_clock;
    const int sr = 48000;
    std::vector<float> l, r;
    hitsSignal (sr, 20.0, l, r);
    const float* in[2] = { l.data(), r.data() };
    const int length = static_cast<int> (l.size());
    const gss::Key key { 9, gss::Mode::major };
    gss::AssetBuildOptions options;
    options.threads = 2;
    gss::buildSlotAsset (in, 2, length, sr, key, options);  // warm-up
    auto started = Clock::now();
    gss::buildSlotAsset (in, 2, length, sr, key, options);
    const double whole = std::chrono::duration<double> (Clock::now() - started).count();

    std::atomic<bool> cancel { false };
    options.cancel = &cancel;
    double latest = 0.0;
    bool allStopped = true;
    for (double part : { 0.1, 0.3, 0.5, 0.65 })
    {
        cancel.store (false);
        const double at = part * whole;
        std::thread stopper ([&cancel, at] {
            std::this_thread::sleep_for (std::chrono::duration<double> (at));
            cancel.store (true);
        });
        started = Clock::now();
        bool stopped = false;
        try { gss::buildSlotAsset (in, 2, length, sr, key, options); }
        catch (const gss::AnalysisCancelled&) { stopped = true; }
        catch (...) {}
        stopper.join();
        const double late = std::chrono::duration<double> (Clock::now() - started).count() - at;
        std::printf ("  analysis (%.2f s whole) cancelled at %.0f %%: %s %.3f s later\n", whole, 100.0 * part,
                     stopped ? "stopped" : "NOT stopped", late);
        allStopped = allStopped && stopped;
        latest = std::max (latest, late);
    }
    CHECK (allStopped && latest < std::max (0.25, 0.25 * whole));

    // With the flag already set, the stages stop before doing their work.
    cancel.store (true);
    bool splitStopped = false, nmfStopped = false;
    {
        std::vector<float> parts[2] = { std::vector<float> (l.size()), std::vector<float> (r.size()) };
        float* out[2] = { parts[0].data(), parts[1].data() };
        try { gss::splitTransients (in, 2, length, out, 2, {}, &cancel); }
        catch (const gss::AnalysisCancelled&) { splitStopped = true; }
        catch (...) {}
    }
    {
        const std::vector<float> V (static_cast<std::size_t> (40 * 64), 1.0f);
        try { gss::factorise (V.data(), 40, 64, 4, 50, 23.4, 1, 2, false, &cancel); }
        catch (const gss::AnalysisCancelled&) { nmfStopped = true; }
        catch (...) {}
    }
    CHECK (splitStopped && nmfStopped);

    cancel.store (false);
    options.nmfIterations = 5;
    bool ran = true;
    try { gss::buildSlotAsset (in, 2, sr, sr, key, options); }
    catch (...) { ran = false; }
    CHECK (ran);
}

// --- Per-layer playheads (stage 3, S3-1) ---

// A low tone (220 Hz) and a high one (1760 Hz), each gated on for half of every `period`
// seconds, the high one a quarter period later, every onset an attack (twice as loud, falling
// back within about 30 ms): two real NMF layers take one tone each, dark to bright.
void gatedTones (int sr, double seconds, double period, std::vector<float>& left, std::vector<float>& right)
{
    const int n = static_cast<int> (seconds * sr);
    left.assign (static_cast<std::size_t> (n), 0.0f);
    right.assign (left.size(), 0.0f);
    const auto gate = [period] (double t) {
        const double phase = std::fmod (t, period);
        if (phase >= 0.5 * period)
            return 0.0;
        const double edge = std::min ({ 1.0, phase / 0.005, (0.5 * period - phase) / 0.005 });
        return edge * (0.5 + 1.5 * std::exp (-phase / 0.01));
    };
    for (int i = 0; i < n; ++i)
    {
        const double t = static_cast<double> (i) / sr;
        const double low = gate (t) * 0.3 * std::sin (6.283185307179586 * 220.0 * t);
        const double high = gate (t + 0.75 * period) * 0.15 * std::sin (6.283185307179586 * 1760.0 * t);
        left[static_cast<std::size_t> (i)] = static_cast<float> (low + high);
        right[static_cast<std::size_t> (i)] = static_cast<float> (0.9 * low + 1.1 * high);
    }
}

// The power at hz of x (left channel, `count` samples from `from`) every 10 ms (40 ms Hann).
std::vector<double> toneEnvelope (const std::vector<float>& x, std::size_t from, std::size_t count, int sr, double hz)
{
    const int width = sr / 25, step = sr / 100;
    std::vector<double> out;
    for (std::size_t at = from; at + static_cast<std::size_t> (width) <= from + count && at + static_cast<std::size_t> (width) <= x.size(); at += static_cast<std::size_t> (step))
    {
        double re = 0.0, im = 0.0;
        for (int j = 0; j < width; ++j)
        {
            const double w = 0.5 - 0.5 * std::cos (6.283185307179586 * j / width);
            const double v = x[at + static_cast<std::size_t> (j)] * w, a = 6.283185307179586 * hz * j / sr;
            re += v * std::cos (a);
            im -= v * std::sin (a);
        }
        out.push_back (re * re + im * im);
    }
    return out;
}

// How much later (seconds, a multiple of 10 ms in [-0.5, maxLag]) `heard` follows `source`
// read from `sourceStart` frames on: the lag with the best correlation.
double bestLag (const std::vector<double>& heard, const std::vector<double>& source, int sourceStart, double maxLag)
{
    double best = -1e300, lag = 0.0;
    for (int d = -50; d <= static_cast<int> (maxLag * 100.0); ++d)
    {
        double sum = 0.0, hh = 0.0, ss = 0.0;
        for (std::size_t i = 0; i < heard.size(); ++i)
        {
            const long j = static_cast<long> (i) + sourceStart - d;
            if (j < 0 || j >= static_cast<long> (source.size()))
                continue;
            sum += heard[i] * source[static_cast<std::size_t> (j)];
            hh += heard[i] * heard[i];
            ss += source[static_cast<std::size_t> (j)] * source[static_cast<std::size_t> (j)];
        }
        const double corr = hh > 0.0 && ss > 0.0 ? sum / std::sqrt (hh * ss) : -1.0;
        if (corr > best)
        {
            best = corr;
            lag = d / 100.0;
        }
    }
    return lag;
}

// The layers' programs: offsets (heard later reads earlier), the speed and spray limits, a
// frozen layer, gains, the global timeline wrapping round the sample; and the defaults
// unlayered.
void testLayerPrograms()
{
    std::array<gss::GrainProgram, gss::InstrumentSettings::maxLayers> p {};
    gss::InstrumentSettings s;
    CHECK (! gss::Instrument::layerPrograms (s, 6, 0.0, 10.0, p));
    CHECK (p[0].offsetSec == 0.0 && ! std::signbit (p[0].offsetSec) && p[5].speedScale == 1.0 && p[5].gain == 1.0f);
    s.grains.speed = 3.0;
    s.grains.spraySec = 0.3;
    s.layers[0].offsetSec = 0.5;
    s.layers[1].speedScale = 2.0;  // 6x: capped to 4x
    s.layers[2].frozen = true;
    s.layers[3].sprayScale = 4.0;  // 1.2 s: capped to 0.4 s
    s.layers[4].gain = 0.25f;
    s.layers[5].speedScale = 0.5;
    CHECK (gss::Instrument::layerPrograms (s, 6, 0.0, 10.0, p));
    CHECK (p[0].offsetSec == -0.5 && std::abs (p[1].speedScale - 4.0 / 3.0) < 1e-12 && p[2].speedScale == 0.0);
    CHECK (std::abs (p[3].sprayScale - 0.4 / 0.3) < 1e-12 && p[4].gain == 0.25f && p[5].speedScale == 0.5);
    CHECK (p[6].offsetSec == 0.0 && p[6].speedScale == 1.0);  // beyond the asset's layers: defaults
    // The main playhead past the limits on its own: the layers are not slowed below it.
    s = {};
    s.grains.speed = 5.0;
    s.layers[0].speedScale = 2.0;
    gss::Instrument::layerPrograms (s, 1, 0.0, 10.0, p);
    CHECK (p[0].speedScale == 1.0);
    // Global sync: 7 s along at speed 2 (and 1 for a half-speed layer) in a 10 s sample, from 4 s:
    // the positions (start included) wrap round the sample, 18 -> 8 s and 11 -> 1 s.
    s = {};
    s.grains.startSec = 4.0;
    s.grains.speed = 2.0;
    s.layers[1].speedScale = 0.5;
    CHECK (gss::Instrument::layerPrograms (s, 2, 7.0, 10.0, p));
    CHECK (std::abs (s.grains.startSec + p[0].offsetSec - 8.0) < 1e-12 && std::abs (s.grains.startSec + p[1].offsetSec - 1.0) < 1e-12);
    // A host's parameter round trip a hair off the defaults: still the main playhead.
    s = {};
    s.layers[0].speedScale = 1.0000001;
    s.layers[0].sprayScale = 0.99999994;
    s.layers[0].offsetSec = 1e-9;
    s.layers[0].gain = 1.0000001f;
    CHECK (! gss::Instrument::layerPrograms (s, 1, 0.0, 10.0, p));
}

gss::SlotAsset twoLayerAsset (const std::vector<float>& l, const std::vector<float>& r, int sr, bool transients)
{
    gss::AssetBuildOptions options;
    options.numLayers = 2;
    options.splitTransients = transients;
    options.nmfIterations = 120;
    const float* in[2] = { l.data(), r.data() };
    return gss::buildSlotAsset (in, 2, static_cast<int> (l.size()), sr, gss::Key { 9, gss::Mode::major }, options);
}

// One long note with these layers' playheads; the left channel.
std::vector<float> playLayers (const gss::SlotAsset& asset, const gss::TimeBandLayoutTable& layouts, float shape, double startSec,
                               const std::array<gss::LayerPlayhead, gss::InstrumentSettings::maxLayers>& layers, double seconds,
                               bool timeAndTiles = true, double spray = 0.02, std::uint64_t seed = 0)
{
    const int sr = asset.sampleRate;
    gss::InstrumentSettings settings;
    settings.grains.shape = shape;
    settings.grains.startSec = startSec;
    settings.grains.spraySec = spray;
    settings.layers = layers;
    gss::Instrument instrument;
    instrument.prepare (asset, layouts, nullptr);
    instrument.setSettings (settings);
    instrument.setOffline (true);
    instrument.setPartsForTests (timeAndTiles, timeAndTiles);
    instrument.setNoteCountForTests (seed);
    auto out = playPhrase (instrument, { { 60, 0, 0.0, seconds } }, sr, seconds, 256);
    out.resize (out.size() / 2);
    return out;
}

// Each layer's playhead: the bright layer offset (its tone, and its share of the attacks, heard
// that much later), frozen, faster, quieter, muted; the dark one stays on the main playhead. At
// a time-only, a crossfaded and a tiles-only shape.
void testLayerPlayheads()
{
    const int sr = 48000;
    const double period = 2.0, start = 2.0, seconds = 7.0;
    std::vector<float> l, r;
    gatedTones (sr, 12.0, period, l, r);
    const gss::SlotAsset asset = twoLayerAsset (l, r, sr, true);
    CHECK (validateSlotAsset (asset).empty() && asset.transientH.size() == 2 * static_cast<std::size_t> (asset.numFrames));
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    const auto latency = 256;
    const auto lowSource = toneEnvelope (l, 0, l.size(), sr, 220.0), highSource = toneEnvelope (l, 0, l.size(), sr, 1760.0);
    const int from = static_cast<int> (start * 100.0);
    const auto skip = static_cast<std::size_t> (latency + sr / 2);  // the latency, then half a second in
    const int skipFrames = 50;                                      // half a second of the note
    const auto power = [] (const std::vector<double>& e) {
        double sum = 0.0;
        for (double v : e)
            sum += v;
        return sum / std::max<std::size_t> (1, e.size());
    };
    for (float shape : { 0.0f, 0.5f, 1.0f })
    {
        std::array<gss::LayerPlayhead, gss::InstrumentSettings::maxLayers> layers {};
        const auto plain = playLayers (asset, layouts, shape, start, layers, seconds);
        const auto plainHigh = toneEnvelope (plain, skip, plain.size() - skip, sr, 1760.0);
        layers[1].offsetSec = 0.3;
        const auto later = playLayers (asset, layouts, shape, start, layers, seconds);
        const double highLag = bestLag (toneEnvelope (later, skip, later.size() - skip, sr, 1760.0), highSource, from + skipFrames, 0.8);
        const double lowLag = bestLag (toneEnvelope (later, skip, later.size() - skip, sr, 220.0), lowSource, from + skipFrames, 0.8);
        // The levels, over six notes. A layer with a playhead of its own draws its grains apart
        // from the main ones', so one note against another is a draw of its own: where grains and
        // tiles cross (shape 0.5) the dark tone wanders by about a dB either way from note to
        // note, and another compiler's rounding draws differently again. The mean says what the
        // gain does.
        const int levelNotes = 6;
        double plainHighs = 0.0, plainLows = 0.0, quieterHighs = 0.0, quieterLows = 0.0, lowFrom = 1e300, lowTo = -1e300;
        for (int note = 0; note < levelNotes; ++note)
        {
            const auto seed = static_cast<std::uint64_t> (note);
            layers[1] = {};
            const auto full = playLayers (asset, layouts, shape, start, layers, seconds, true, 0.02, seed);
            layers[1].gain = 0.25f;
            const auto quieter = playLayers (asset, layouts, shape, start, layers, seconds, true, 0.02, seed);
            const double fullLow = power (toneEnvelope (full, skip, full.size() - skip, sr, 220.0));
            const double quieterLow = power (toneEnvelope (quieter, skip, quieter.size() - skip, sr, 220.0));
            plainHighs += power (toneEnvelope (full, skip, full.size() - skip, sr, 1760.0));
            quieterHighs += power (toneEnvelope (quieter, skip, quieter.size() - skip, sr, 1760.0));
            plainLows += fullLow;
            quieterLows += quieterLow;
            lowFrom = std::min (lowFrom, 10.0 * std::log10 (quieterLow / fullLow));
            lowTo = std::max (lowTo, 10.0 * std::log10 (quieterLow / fullLow));
        }
        const double highDb = 10.0 * std::log10 (quieterHighs / plainHighs), lowDb = 10.0 * std::log10 (quieterLows / plainLows);
        layers[1] = {};
        layers[1].gain = 0.0f;
        const auto muted = playLayers (asset, layouts, shape, start, layers, seconds);
        const double mutedDb = 10.0 * std::log10 (power (toneEnvelope (muted, skip, muted.size() - skip, sr, 1760.0)) / power (plainHigh) + 1e-30);
        std::printf ("  layer playheads, shape %.1f: bright layer 0.3 s later heard %.2f s later (dark %+.2f s); at -12 dB %+.1f dB "
                     "(dark %+.1f dB over %d notes, one alone from %+.1f to %+.1f); muted %.0f dB\n",
                     shape, highLag, lowLag, highDb, lowDb, levelNotes, lowFrom, lowTo, mutedDb);
        // On time at every shape (the tiles read half their window ahead: they sound with the grains).
        CHECK (std::abs (highLag - 0.3) <= 0.03 && std::abs (lowLag) <= 0.03);
        CHECK (std::abs (highDb + 12.0) < 1.5 && std::abs (lowDb) < 1.0 && mutedDb < -30.0);
        CHECK (lowFrom > -3.0 && lowTo < 3.0);  // (no single note far out)
    }
    // Frozen where the high tone sounds: it keeps sounding; the low one keeps its gating.
    {
        std::array<gss::LayerPlayhead, gss::InstrumentSettings::maxLayers> layers {};
        layers[1].frozen = true;
        const double frozenAt = start + 0.75;  // the high tone on (its gate starts a quarter period in)
        const auto held = playLayers (asset, layouts, 0.3f, frozenAt, layers, seconds);
        const auto high = toneEnvelope (held, skip, held.size() - skip, sr, 1760.0), low = toneEnvelope (held, skip, held.size() - skip, sr, 220.0);
        // Highest over lowest half-second mean (the cloud's own fluctuation averages out).
        const auto swing = [] (const std::vector<double>& e) {
            double lo = 1e300, hi = 0.0;
            for (std::size_t at = 0; at + 50 <= e.size(); at += 50)
            {
                double sum = 0.0;
                for (std::size_t i = at; i < at + 50; ++i)
                    sum += e[i];
                lo = std::min (lo, sum / 50.0);
                hi = std::max (hi, sum / 50.0);
            }
            return 10.0 * std::log10 ((hi + 1e-30) / (lo + 1e-30));
        };
        std::printf ("  layer playheads: bright layer frozen, its tone swings %.1f dB (dark, moving: %.1f dB)\n", swing (high), swing (low));
        CHECK (swing (high) < 10.0 && swing (low) > 40.0);
    }
    // Twice as fast: the bright layer's gating comes every second instead of every two (the
    // time-domain grains and the tiles).
    for (float shape : { 0.3f, 1.0f })
    {
        std::array<gss::LayerPlayhead, gss::InstrumentSettings::maxLayers> layers {};
        layers[1].speedScale = 2.0;
        const auto fast = playLayers (asset, layouts, shape, start, layers, 4.0);
        const auto high = toneEnvelope (fast, skip, fast.size() - skip, sr, 1760.0);
        // The speed whose reading of the source's gating matches best (the cloud's own
        // fluctuation blurs any single period estimate).
        double bestSpeed = 0.0, best = -1e300;
        for (double speed : { 1.0, 1.5, 2.0, 2.5, 3.0 })
        {
            double sum = 0.0, hh = 0.0, ss = 0.0;
            for (std::size_t i = 0; i < high.size(); ++i)
            {
                const auto j = static_cast<std::size_t> (std::lround ((start + speed * (0.5 + i / 100.0)) * 100.0));
                if (j >= highSource.size())
                    break;
                sum += high[i] * highSource[j];
                hh += high[i] * high[i];
                ss += highSource[j] * highSource[j];
            }
            const double corr = sum / std::sqrt (hh * ss + 1e-300);
            if (corr > best)
            {
                best = corr;
                bestSpeed = speed;
            }
        }
        std::printf ("  layer playheads, shape %.1f: bright layer at 2x reads the source's gating best at %.1fx\n", shape, bestSpeed);
        // The tiles move their starts at the playhead's speed but read on at 1x within a tile
        // (as before stage 3): their gating blurs between 2x and more, but not 1x.
        CHECK (shape < 0.6f ? bestSpeed == 2.0 : bestSpeed >= 1.5);
    }
    // A layer reading before the sample's start is silent there in the tiles too (as its grains;
    // the main playhead's tiles hold the first frame, as before): the dark layer 2 s late from
    // 0.5 s reads before the start for the first 1.5 s.
    {
        std::array<gss::LayerPlayhead, gss::InstrumentSettings::maxLayers> layers {};
        const auto plainStart = playLayers (asset, layouts, 1.0f, 0.5, layers, 2.0);
        layers[0].offsetSec = 2.0;
        const auto beforeStart = playLayers (asset, layouts, 1.0f, 0.5, layers, 2.0);
        const auto early = static_cast<std::size_t> (latency + 0.3 * sr), span = static_cast<std::size_t> (0.9 * sr);
        const double before = power (toneEnvelope (beforeStart, early, span, sr, 220.0)), plainLow = power (toneEnvelope (plainStart, early, span, sr, 220.0));
        std::printf ("  layer playheads: dark layer reading before the start, its tone in the tiles %.0f dB against on time\n",
                     10.0 * std::log10 (before / plainLow + 1e-30));
        CHECK (before < 1e-3 * plainLow);
    }
    // Muting a layer leaves the others' attacks as they were (their random draws do not move):
    // against the same layer at -80 dB they differ by its trace only. (The tiles keep their draws
    // too, but no measure here can tell: their phases follow the output's peaks and their make-up
    // gain the summed power, both of which a muted layer moves.)
    {
        std::array<gss::LayerPlayhead, gss::InstrumentSettings::maxLayers> layers {};
        layers[1].offsetSec = 0.3;
        layers[0].gain = 1e-4f;
        const auto faint = playLayers (asset, layouts, 0.3f, start, layers, 2.0, false);
        layers[0].gain = 0.0f;
        const auto muted = playLayers (asset, layouts, 0.3f, start, layers, 2.0, false);
        double worst = 0.0, peak = 0.0;
        for (std::size_t i = 0; i < faint.size(); ++i)
        {
            worst = std::max (worst, static_cast<double> (std::abs (faint[i] - muted[i])));
            peak = std::max (peak, static_cast<double> (std::abs (muted[i])));
        }
        std::printf ("  layer playheads, a layer muted: the attacks left within %.1e of their peak %.2f\n", worst, peak);
        CHECK (peak > 0.01 && worst < 2e-3 * peak);
    }
    // The attacks alone: the bright layer's share of them follows its playhead (against the
    // stored transient part).
    {
        std::vector<float> stored (static_cast<std::size_t> (asset.numSamples));
        for (int i = 0; i < asset.numSamples; ++i)
            stored[static_cast<std::size_t> (i)] = gss::dsp::halfToFloat (asset.transientChannel (0)[i]);
        const auto lowAttacks = toneEnvelope (stored, 0, stored.size(), sr, 220.0), highAttacks = toneEnvelope (stored, 0, stored.size(), sr, 1760.0);
        std::array<gss::LayerPlayhead, gss::InstrumentSettings::maxLayers> layers {};
        layers[1].offsetSec = 0.3;
        const auto attacks = playLayers (asset, layouts, 0.3f, start, layers, seconds, false, 0.15);
        const double highLag = bestLag (toneEnvelope (attacks, skip, attacks.size() - skip, sr, 1760.0), highAttacks, from + skipFrames, 0.8);
        const double lowLag = bestLag (toneEnvelope (attacks, skip, attacks.size() - skip, sr, 220.0), lowAttacks, from + skipFrames, 0.8);
        std::printf ("  layer playheads, the attacks alone: the bright layer's heard %.2f s later, the dark layer's %+.2f s\n", highLag, lowLag);
        CHECK (std::abs (highLag - 0.3) <= 0.03 && std::abs (lowLag) <= 0.03);
    }
}

// Levels with the layers' playheads apart (K9 for every layer at its own position): on material
// whose statistics hold over time, the output keeps the level it has with them together (each
// part, and the attacks alone), at every shape.
void testLayerLevels()
{
    const int sr = 48000;
    std::vector<float> l, r;
    hitsSignal (sr, 10.0, l, r);
    gss::AssetBuildOptions options = engineOptions();
    options.splitTransients = true;
    const float* in[2] = { l.data(), r.data() };
    const gss::SlotAsset asset = gss::buildSlotAsset (in, 2, static_cast<int> (l.size()), sr, gss::Key { 9, gss::Mode::major }, options);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    // Mean power over several notes (seeds).
    const auto level = [&] (float shape, const std::array<gss::LayerPlayhead, gss::InstrumentSettings::maxLayers>& layers, bool all,
                            int notes, double seconds) {
        double sum = 0.0;
        for (int seed = 0; seed < notes; ++seed)
            sum += std::pow (10.0, rmsDb (playLayers (asset, layouts, shape, 2.5, layers, seconds, all, 0.15, static_cast<std::uint64_t> (seed)),
                                          static_cast<std::size_t> (sr)) / 10.0);
        return 10.0 * std::log10 (sum / notes);
    };
    // The transient part's own power where the notes read (2.5 s on, the offset layers from 1 s).
    double stored = 0.0;
    for (int c = 0; c < 2; ++c)
        for (int i = sr; i < 8 * sr; ++i)
        {
            const double v = gss::dsp::halfToFloat (asset.transientChannel (c)[i]);
            stored += v * v;
        }
    const double storedDb = 10.0 * std::log10 (stored / (2.0 * 7.0 * sr));
    double worst = 0.0, worstAttacks = 0.0;
    std::printf ("  layer levels, layers 0.3 s apart against together, dB (the attacks alone: together / apart against the stored part):");
    for (float shape : { 0.0f, 0.3f, 0.5f, 0.8f, 1.0f })
    {
        std::array<gss::LayerPlayhead, gss::InstrumentSettings::maxLayers> together {}, apart {};
        for (int k = 0; k < asset.numLayers; ++k)
            apart[static_cast<std::size_t> (k)].offsetSec = 0.3 * k;
        const double whole = level (shape, apart, true, 4, 4.0) - level (shape, together, true, 4, 4.0);
        // A coherent cloud of attacks swings by a decibel or more from note to note: longer and more notes.
        const double attacksTogether = level (shape, together, false, 6, 6.0) - storedDb;
        const double attacksApart = level (shape, apart, false, 6, 6.0) - storedDb;
        std::printf (" %.1f %+.2f (%+.2f / %+.2f);", shape, whole, attacksTogether, attacksApart);
        worst = std::max (worst, std::abs (whole));
        worstAttacks = std::max (worstAttacks, std::abs (attacksApart - attacksTogether));
    }
    std::printf ("\n");
    CHECK (worst < 1.5 && worstAttacks < 1.0);
}

// Global sync: a note starts where the shared timeline is, which runs while a note is held (or
// all the time); retriggering starts every note at the start position. A rising tone tells
// where a note reads.
void testGlobalSync()
{
    const int sr = 48000;
    const int n = 14 * sr;
    std::vector<float> l (static_cast<std::size_t> (n)), r;
    double phase = 0.0;
    for (int i = 0; i < n; ++i)
    {
        phase += 6.283185307179586 * 300.0 * std::exp2 (static_cast<double> (i) / sr / 8.0) / sr;  // an octave every 8 s
        l[static_cast<std::size_t> (i)] = static_cast<float> (0.3 * std::sin (phase));
    }
    r = l;
    const gss::SlotAsset asset = stereoAsset (l, r, sr);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    const double start = 1.0;
    // warmUp: 3 s played (and the timeline run) first, then reset(); at >= 0: the timeline put there.
    const auto secondNoteHz = [&] (gss::PlayheadMode mode, bool runFree, bool warmUp = false, double at = -1.0) {
        gss::InstrumentSettings settings;
        settings.grains.shape = 0.3f;
        settings.grains.startSec = start;
        settings.grains.spraySec = 0.02;
        settings.playheadMode = mode;
        settings.runFree = runFree;
        gss::Instrument instrument;
        instrument.prepare (asset, layouts, nullptr);
        instrument.setSettings (settings);
        instrument.setOffline (true);
        if (warmUp)
        {
            playPhrase (instrument, { { 60, 0, 0.0, 2.0 } }, sr, 3.0, 256);
            instrument.reset();
        }
        if (at >= 0.0)
            instrument.setTimelineSeconds (at);
        auto out = playPhrase (instrument, { { 60, 0, 0.0, 1.0 }, { 62, 0, 3.0, 1.0 } }, sr, 3.7, 256);
        out.resize (out.size() / 2);
        // About 0.3 s into the second note (its dominant tone over 32768 samples ending there).
        out.resize (static_cast<std::size_t> (3.0 * sr) + 256 + static_cast<std::size_t> (0.3 * sr) + 16384);
        return dominantHz (out, sr);
    };
    const auto expected = [&] (double along) { return 300.0 * std::exp2 ((start + along + 0.3) / 8.0); };
    const double retrigger = secondNoteHz (gss::PlayheadMode::retrigger, false);
    const double held = secondNoteHz (gss::PlayheadMode::globalSync, false);
    const double free = secondNoteHz (gss::PlayheadMode::globalSync, true);
    const double afterReset = secondNoteHz (gss::PlayheadMode::globalSync, true, true);
    const double fromSong = secondNoteHz (gss::PlayheadMode::globalSync, true, false, 5.0);
    std::printf ("  global sync, the second note: retriggered %.0f Hz (expected %.0f), synced %.0f Hz (%.0f, the timeline ran 1 s), running free %.0f Hz (%.0f); "
                 "after a reset %.0f Hz (%.0f), the timeline put at 5 s %.0f Hz (%.0f)\n",
                 retrigger, expected (0.0), held, expected (1.0), free, expected (3.0), afterReset, expected (3.0), fromSong, expected (8.0));
    CHECK (std::abs (retrigger / expected (0.0) - 1.0) < 0.03 && std::abs (held / expected (1.0) - 1.0) < 0.03
           && std::abs (free / expected (3.0) - 1.0) < 0.03);
    CHECK (std::abs (afterReset / expected (3.0) - 1.0) < 0.03 && std::abs (fromSong / expected (8.0) - 1.0) < 0.03);

    // A render after reset() repeats the first, bit for bit (the timeline, the notes' seeds, the
    // tiles' make-up history and the voices' order start over): grains and tiles, one layer apart.
    gss::InstrumentSettings settings;
    settings.grains.shape = 0.5f;
    settings.grains.startSec = start;
    settings.playheadMode = gss::PlayheadMode::globalSync;
    settings.runFree = true;
    settings.layers[2].offsetSec = 0.3;
    gss::Instrument instrument;
    instrument.prepare (asset, layouts, nullptr);
    instrument.setSettings (settings);
    instrument.setOffline (true);
    const std::vector<PhraseNote> phrase { { 60, 0, 0.1, 0.7 }, { 62, 1, 0.5, 0.8 }, { 64, 2, 1.0, 0.5 } };
    const auto first = playPhrase (instrument, phrase, sr, 2.0, 256);
    instrument.reset();
    const auto again = playPhrase (instrument, phrase, sr, 2.0, 256);
    std::printf ("  instrument: a render after reset() %s the first\n", first == again ? "repeats" : "DIFFERS FROM");
    CHECK (first == again);
}

// Loop (2026-11-21, the user: "the playhead stops when it reaches the end; I want it to loop"): a
// held note whose playhead passes the timeline's end goes on from its start (a sample of four
// tones, a second each, tells where it reads), round after round, at a time-only, a crossfaded and
// a tiles-only shape, in Retrigger and in Global sync; off, it reads on past the end (the grains
// silent there, as before); Hold is as it was. Layers apart: each wraps on its own when it comes
// to the end, none before.
void testLoop()
{
    const int sr = 48000;
    const double length = 4.0, start = 3.0;
    const double tones[4] { 330.0, 440.0, 550.0, 660.0 };
    const int n = static_cast<int> (length * sr);
    std::vector<float> l (static_cast<std::size_t> (n)), r;
    for (int i = 0; i < n; ++i)
    {
        const double t = static_cast<double> (i) / sr, in = t - std::floor (t);
        const double edge = std::min ({ 1.0, in / 0.01, (1.0 - in) / 0.01 });  // (each tone in and out over 10 ms)
        l[static_cast<std::size_t> (i)] = static_cast<float> (0.3 * edge * std::sin (6.283185307179586 * tones[std::min (3, static_cast<int> (t))] * t));
    }
    r = l;
    const gss::SlotAsset asset = stereoAsset (l, r, sr);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    const auto play = [&] (float shape, gss::PlayheadMode mode, bool loop) {
        gss::InstrumentSettings settings;
        settings.grains.shape = shape;
        settings.grains.startSec = start;
        settings.grains.spraySec = 0.02;
        settings.snapStrength = 0.0f;
        settings.playheadMode = mode;
        settings.loop = loop;
        gss::Instrument instrument;
        instrument.prepare (asset, layouts, nullptr);
        instrument.setSettings (settings);
        instrument.setOffline (true);
        auto out = playPhrase (instrument, { { 60, 0, 0.0, 6.4 } }, sr, 6.4, 256);
        out.resize (out.size() / 2);
        return out;
    };
    // About a time of the note (0.3 s around it): each tone's power.
    const auto heard = [&] (const std::vector<float>& out, double at) {
        std::array<double, 4> powers {};
        const auto from = static_cast<std::size_t> ((at - 0.15) * sr) + 256;
        for (std::size_t k = 0; k < 4; ++k)
            for (const double v : toneEnvelope (out, from, static_cast<std::size_t> (0.3 * sr), sr, tones[k]))
                powers[k] += v;
        return powers;
    };
    // The tone heard there (0 .. 3: the sample's second), if it is 10 dB over every other; -1: none is.
    const auto second = [] (const std::array<double, 4>& powers) {
        const auto best = static_cast<std::size_t> (std::max_element (powers.begin(), powers.end()) - powers.begin());
        for (std::size_t k = 0; k < 4; ++k)
            if (k != best && powers[k] > 0.1 * powers[best])
                return -1;
        return powers[best] > 0.0 ? static_cast<int> (best) : -1;
    };
    const auto total = [] (const std::array<double, 4>& powers) { return powers[0] + powers[1] + powers[2] + powers[3]; };
    for (const float shape : { 0.0f, 0.5f, 1.0f })
    {
        const auto looped = play (shape, gss::PlayheadMode::retrigger, true);
        const auto once = play (shape, gss::PlayheadMode::retrigger, false);
        // 0.5 s in: at 3.5 s of the sample either way. 2.3 s in: round once, at 1.3 s. 5.5 s in: round twice, at 0.5 s.
        const auto before = heard (looped, 0.5), round1 = heard (looped, 2.3), round2 = heard (looped, 5.5);
        const double past = 10.0 * std::log10 (total (heard (once, 2.3)) / total (heard (once, 0.5)) + 1e-30);
        std::printf ("  loop, shape %.1f: 0.5 s in the sample's second %d is heard (3 expected); round once %d (1) at %+.1f dB; round twice %d (0) at %+.1f dB; "
                     "not looped, past the end %.0f dB\n",
                     shape, second (before), second (round1), 10.0 * std::log10 (total (round1) / total (before)), second (round2),
                     10.0 * std::log10 (total (round2) / total (before)), past);
        CHECK (second (before) == 3 && second (round1) == 1 && second (round2) == 0);
        CHECK (std::abs (10.0 * std::log10 (total (round1) / total (before))) < 4.0 && std::abs (10.0 * std::log10 (total (round2) / total (before))) < 4.0);
        if (shape == 0.0f)
            CHECK (past < -40.0);  // (the grains: silent past the end; the tiles hold what they read last)
        // (until the end the two are the same render)
        bool same = true;
        for (std::size_t i = 0; i < static_cast<std::size_t> (0.6 * sr) && same; ++i)
            same = looped[i] == once[i];
        CHECK (same);
    }
    // Global sync: a held note goes round too. Hold: nothing of it.
    {
        const auto synced = play (0.3f, gss::PlayheadMode::globalSync, true);
        std::printf ("  loop, Global sync: round once the sample's second %d is heard (1 expected)\n", second (heard (synced, 2.3)));
        CHECK (second (heard (synced, 2.3)) == 1);
        CHECK (play (0.3f, gss::PlayheadMode::hold, true) == play (0.3f, gss::PlayheadMode::hold, false));
    }
    // Two layers, the bright one 0.5 s behind (it reads earlier): the main playhead goes round at
    // 1.5 s, the bright layer at 2 s; neither is ever shown past the end.
    {
        std::vector<float> gl, gr;
        gatedTones (sr, 12.0, 2.0, gl, gr);
        const gss::SlotAsset layered = twoLayerAsset (gl, gr, sr, true);
        gss::TimeBandLayoutTable layeredLayouts;
        layeredLayouts.build (sr, layered.fftSize, gss::timeBandSemitones (0.6f));
        gss::InstrumentSettings settings;
        settings.grains.shape = 0.0f;
        settings.grains.startSec = 10.5;
        settings.loop = true;
        settings.layers[1].offsetSec = 0.5;
        gss::Instrument instrument;
        instrument.prepare (layered, layeredLayouts, nullptr);
        instrument.setSettings (settings);
        instrument.setOffline (true);
        std::vector<float> ol (256), orr (256);
        double worst = 0.0, mainAt18 = -1.0, layerAt18 = -1.0, mainAt23 = -1.0, layerAt23 = -1.0;
        for (int block = 0; block * 256 < 3 * sr; ++block)
        {
            if (block == 0)
                instrument.noteOn (60, 0, 1.0f, 0);
            instrument.render (ol.data(), orr.data(), 256);
            double main = 0.0, at[4] {}, spray[4] {};
            float gain[4] {};
            if (instrument.displayPlayheads (main, at, spray, gain, 4) < 2)
                continue;
            worst = std::max ({ worst, main, at[0], at[1] });
            const double t = static_cast<double> ((block + 1) * 256) / sr;
            if (std::abs (t - 1.8) < 0.003)
            {
                mainAt18 = main;
                layerAt18 = at[1];
            }
            if (std::abs (t - 2.3) < 0.003)
            {
                mainAt23 = main;
                layerAt23 = at[1];
            }
        }
        std::printf ("  loop, two layers (the timeline 12 s): 1.8 s in the main playhead at %.2f s, the bright layer at %.2f s; 2.3 s in at %.2f s and %.2f s; "
                     "the farthest shown %.2f s\n",
                     mainAt18, layerAt18, mainAt23, layerAt23, worst);
        CHECK (std::abs (mainAt18 - 0.3) < 0.1 && std::abs (layerAt18 - 11.8) < 0.1 && std::abs (mainAt23 - 0.8) < 0.1 && std::abs (layerAt23 - 0.3) < 0.1);
        CHECK (worst < 12.05);

        // A note started again for another reason (Position moved while it sounds). A playhead
        // that stands still stays where it is put, at the very end too; one that moves and is put
        // at the end goes on from the start; a layer still before the start (it has not come in
        // yet) is left there.
        const auto shownAfter = [&] (double speed, double from, double to, double& layerShown) {
            gss::InstrumentSettings moved = settings;
            moved.grains.speed = speed;
            moved.grains.startSec = from;
            gss::Instrument again;
            again.prepare (layered, layeredLayouts, nullptr);
            again.setSettings (moved);
            again.setOffline (true);
            double main = 0.0, at[4] {}, spray[4] {};
            float gain[4] {};
            for (int block = 0; block * 256 < sr / 2; ++block)
            {
                if (block == 0)
                    again.noteOn (60, 0, 1.0f, 0);
                if (block == 40)
                {
                    moved.grains.startSec = to;
                    again.setSettings (moved);
                }
                again.render (ol.data(), orr.data(), 256);
            }
            again.displayPlayheads (main, at, spray, gain, 4);
            layerShown = at[1];
            return main;
        };
        double layerStill = 0.0, layerMoving = 0.0, layerEarly = 0.0;
        const double still = shownAfter (0.0, 11.9, 12.0, layerStill), moving = shownAfter (1.0, 11.0, 12.0, layerMoving);
        const double early = shownAfter (1.0, 0.1, 0.15, layerEarly);
        std::printf ("  loop, Position moved while a note sounds: put at the end, a still playhead is shown at %.2f s, a moving one at %.2f s; put at 0.15 s, "
                     "the layer 0.5 s behind at %.2f s\n",
                     still, moving, layerEarly);
        CHECK (std::abs (still - 12.0) < 0.01 && moving < 1.0 && std::abs (early - 0.15) < 0.6 && layerEarly < 0.3 && layerEarly > -0.6);
    }
}

// Layer randomization (LayerRandom): nothing drawn at amounts of 0 (any seed gives the plain
// programs); each layer within its amount around its own setting, the same for the same seed,
// others for another; the limits still apply; a frozen layer stays frozen; amounts clamped.
void testLayerRandom()
{
    using Programs = std::array<gss::GrainProgram, gss::InstrumentSettings::maxLayers>;
    const auto same = [] (const Programs& a, const Programs& b) {
        for (std::size_t k = 0; k < a.size(); ++k)
            if (a[k].offsetSec != b[k].offsetSec || a[k].speedScale != b[k].speedScale || a[k].sprayScale != b[k].sprayScale
                || a[k].gain != b[k].gain)
                return false;
        return true;
    };
    Programs plain {}, drawn {}, again {}, other {};
    gss::InstrumentSettings s;
    s.grains.spraySec = 0.1;
    s.layers[1].offsetSec = 0.25;
    s.layers[2].speedScale = 1.5;
    s.layers[3].frozen = true;
    s.layers[4].sprayScale = 0.5;
    gss::Instrument::layerPrograms (s, 6, 0.0, 10.0, plain);
    gss::Instrument::layerPrograms (s, 6, 0.0, 10.0, drawn, 12345);
    CHECK (same (plain, drawn));
    s.layerRandom = { std::numeric_limits<double>::quiet_NaN(), -1.0, 0.0 };  // not numbers, or none
    gss::Instrument::layerPrograms (s, 6, 0.0, 10.0, drawn, 12345);
    CHECK (same (plain, drawn));
    s.layerRandom = { 0.5, 1.0, 1.0 };
    CHECK (gss::Instrument::layerPrograms (s, 6, 0.0, 10.0, drawn, 12345));
    gss::Instrument::layerPrograms (s, 6, 0.0, 10.0, again, 12345);
    gss::Instrument::layerPrograms (s, 6, 0.0, 10.0, other, 999);
    CHECK (same (drawn, again) && ! same (drawn, other));
    bool within = true;
    int distinct = 0;
    double spread = 0.0;
    for (int k = 0; k < 6; ++k)
    {
        const auto i = static_cast<std::size_t> (k);
        const double offset = -drawn[i].offsetSec - s.layers[i].offsetSec;  // the drawn part (heard later: reads earlier)
        within = within && std::abs (offset) <= 0.5 + 1e-12;
        spread += std::abs (offset);
        if (k == 3)
            within = within && drawn[i].speedScale == 0.0;
        else
        {
            const double speed = drawn[i].speedScale / plain[i].speedScale;
            within = within && speed >= 0.5 - 1e-12 && speed <= 2.0 + 1e-12;
        }
        const double spray = drawn[i].sprayScale / plain[i].sprayScale;
        within = within && spray >= 0.5 - 1e-12 && spray <= 2.0 + 1e-12;
        bool fresh = true;
        for (int j = 0; j < k; ++j)
            fresh = fresh && drawn[static_cast<std::size_t> (j)].offsetSec + s.layers[static_cast<std::size_t> (j)].offsetSec
                                 != drawn[i].offsetSec + s.layers[i].offsetSec;
        distinct += fresh ? 1 : 0;
        within = within && drawn[i].gain == plain[i].gain;
    }
    CHECK (within && distinct == 6 && spread / 6 > 0.05);  // apart, not all near their settings
    int speedsApart = 0, spraysApart = 0;  // (layers 0, 1 and 5 have the same settings: their draws set them apart)
    for (std::size_t k : { std::size_t { 1 }, std::size_t { 5 } })
    {
        speedsApart += drawn[k].speedScale != drawn[0].speedScale ? 1 : 0;
        spraysApart += drawn[k].sprayScale != drawn[0].sprayScale ? 1 : 0;
    }
    CHECK (speedsApart == 2 && spraysApart == 2);
    CHECK (drawn[6].offsetSec == 0.0 && drawn[6].speedScale == 1.0);  // beyond the asset's layers: defaults
    // The limits: main speed 3 with speeds drawn up to 4 octaves apart (2 at most), sprays too.
    s = {};
    s.grains.speed = 3.0;
    s.grains.spraySec = 0.3;
    s.layerRandom = { 100.0, 100.0, 100.0 };
    gss::Instrument::layerPrograms (s, 16, 0.0, 10.0, drawn, 7);
    bool capped = true, wide = false;
    for (const auto& p : drawn)
    {
        capped = capped && (p.speedScale <= 1.0 || s.grains.speed * p.speedScale <= gss::Instrument::maxSpeed + 1e-9)
              && (p.sprayScale <= 1.0 || s.grains.spraySec * p.sprayScale <= gss::Instrument::maxSpraySec + 1e-9)
              && std::abs (p.offsetSec) <= gss::Instrument::maxRandomOffsetSec + 1e-12
              && p.speedScale >= std::exp2 (-gss::Instrument::maxRandomOctaves) - 1e-12;
        wide = wide || std::abs (p.offsetSec) > 1.0;
    }
    CHECK (capped && wide);
}

// Steady tones a second each, 40 cents above C4, D4, E4, F#4 ... (MIDI 60.4 + 2k): where the
// playhead reads tells the pitch, and snapping (A major) moves it.
double stepMidi (int k)
{
    return 60.4 + 2.0 * k;
}

gss::SlotAsset stepsAsset (int sr, int steps)
{
    std::vector<float> l (static_cast<std::size_t> (steps * sr));
    double phase = 0.0;
    for (std::size_t i = 0; i < l.size(); ++i)
    {
        const int k = static_cast<int> (i / static_cast<std::size_t> (sr));
        phase += 6.283185307179586 * 440.0 * std::exp2 ((stepMidi (k) - 69.0) / 12.0) / sr;
        l[i] = static_cast<float> (0.3 * std::sin (phase));
    }
    return stereoAsset (l, l, sr);
}

// The power-weighted mean frequency in [lo, hi] Hz of the last 32768 samples (Hann).
double meanHz (const std::vector<float>& x, int sr, double lo, double hi)
{
    const int n = 32768;
    gss::dsp::RealFft fft (n);
    std::vector<float> frame (static_cast<std::size_t> (n));
    const std::size_t offset = x.size() - static_cast<std::size_t> (n);
    for (int i = 0; i < n; ++i)
        frame[static_cast<std::size_t> (i)] = x[offset + static_cast<std::size_t> (i)]
                                            * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * i / n));
    std::vector<std::complex<float>> spec (static_cast<std::size_t> (fft.numBins()));
    fft.forward (frame.data(), spec.data());
    double sum = 0.0, weighted = 0.0;
    for (int b = static_cast<int> (std::ceil (lo * n / sr)); b <= static_cast<int> (hi * n / sr); ++b)
    {
        const double p = std::norm (spec[static_cast<std::size_t> (b)]);
        sum += p;
        weighted += p * b * sr / n;
    }
    return sum > 0.0 ? weighted / sum : 0.0;
}

struct LiveRun
{
    std::vector<float> left, right;
    std::vector<double> main;            // the main playhead after each block (-1: no note)
    std::vector<std::array<double, 4>> layers;  // the first layers' playheads after each block
    gss::Instrument::Stats stats;
};

// One note (key 60, from the start, `noteSeconds` long) with the settings changed before each
// 256-sample block by change (seconds into the render, settings).
template <typename Change>
LiveRun playLive (const gss::SlotAsset& asset, const gss::TimeBandLayoutTable& layouts, gss::InstrumentSettings s, double seconds,
                  double noteSeconds, Change change)
{
    const int sr = asset.sampleRate, block = 256;
    gss::Instrument instrument;
    instrument.prepare (asset, layouts, nullptr);
    instrument.setOffline (true);
    const auto total = static_cast<std::int64_t> (seconds * sr), off = static_cast<std::int64_t> (noteSeconds * sr);
    LiveRun run;
    run.left.assign (static_cast<std::size_t> (total), 0.0f);
    run.right.assign (run.left.size(), 0.0f);
    std::vector<float>& right = run.right;
    for (std::int64_t at = 0; at < total; at += block)
    {
        change (static_cast<double> (at) / sr, s);
        instrument.setSettings (s);
        const int n = static_cast<int> (std::min<std::int64_t> (block, total - at));
        if (at == 0)
            instrument.noteOn (60, 0, 1.0f, 0);
        if (off >= at && off < at + n)
            instrument.noteOff (60, static_cast<int> (off - at));
        instrument.render (run.left.data() + at, right.data() + at, n);
        double main = 0.0, where[16], spray[16];
        float gain[16];
        const int layers = instrument.displayPlayheads (main, where, spray, gain, 16);
        run.main.push_back (layers > 0 ? main : -1.0);
        std::array<double, 4> first { -1.0, -1.0, -1.0, -1.0 };
        for (int k = 0; k < std::min (layers, 4); ++k)
            first[static_cast<std::size_t> (k)] = where[k];
        run.layers.push_back (first);
    }
    run.stats = instrument.stats();
    return run;
}

double meanPower (const std::vector<float>& x, double fromSec, double toSec, int sr)
{
    const auto from = static_cast<std::size_t> (std::max (0.0, fromSec) * sr);
    const auto to = std::min (x.size(), static_cast<std::size_t> (std::max (0.0, toSec) * sr));
    double sum = 0.0;
    for (std::size_t i = from; i < to; ++i)
        sum += static_cast<double> (x[i]) * x[i];
    return to > from ? sum / static_cast<double> (to - from) : 0.0;
}

// Hold mode and live changes (Instrument::setSettings while a note sounds), on steady tones a
// second each (where the playhead reads tells the pitch; snapping into A major moves it):
// - hold: the playheads stay where the note starts (the pitch 1.5 s on as at first; the same
//   render as speed 0); retriggered, the pitch rises;
// - switched to retrigger while held: it reads on from where it stood, no restart;
// - Position moved: the note starts again there on a new voice, once;
// - Position nudged every 100 ms (on noise): the crossfades keep the power (equal power: a
//   linear crossfade of the two voices would lose a third of it);
// - Position moved every block: at most one restart every 40 ms, ending where the knob does;
// - the release made longer during the release: the note sounds on;
// - grain settings changed live: the note carries on (no restart) and sounds different;
// - snap strength turned up: the tiles at once; the time-domain grains held: their streams
//   rendered again where the grains read (2026-11-13: no restart; before, one); moving: from the
//   frames rendered next, no restart; moved every block while held: no restart either, and the
//   strength it ends at;
// - the same changes at the same times repeat bit for bit.
// Pitches: the tiles' are exact; the time-domain grains', at a still playhead (or sprayed),
// spread over their envelope's band (their phases at random), so they are compared by the
// band's mean frequency, with long grains.
void testLiveChanges()
{
    const int sr = 48000;
    const gss::SlotAsset asset = stepsAsset (sr, 10);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    const auto stepHz = [] (int k, bool snapped) {
        const double midi = stepMidi (k);
        return 440.0 * std::exp2 (((snapped ? gss::snapMidi (midi, gss::Key { 9, gss::Mode::major }) : midi) - 69.0) / 12.0);
    };
    const double latency = 256.0 / sr;
    gss::InstrumentSettings base;  // the tiles: exact pitches
    base.grains.shape = 1.0f;
    base.grains.startSec = 2.5;  // the middle of the third tone
    base.grains.spraySec = 0.02;
    base.playheadMode = gss::PlayheadMode::hold;
    base.snapStrength = 0.0f;
    gss::InstrumentSettings grains = base;  // the time-domain grains, long
    grains.grains.shape = 0.3f;
    grains.grains.lengthScale = 4.0f;
    const auto none = [] (double, gss::InstrumentSettings&) {};
    const auto upTo = [sr] (const std::vector<float>& x, double sec) {
        return std::vector<float> (x.begin(), x.begin() + static_cast<std::ptrdiff_t> (sec * sr));
    };
    const auto near = [] (double hz, double expected, double cents) { return std::abs (1200.0 * std::log2 (hz / expected)) < cents; };

    // Hold.
    const LiveRun hold = playLive (asset, layouts, base, 2.2, 3.0, none);
    const double early = dominantHz (upTo (hold.left, 0.9), sr), late = dominantHz (hold.left, sr);
    bool still = true;
    for (std::size_t b = 2; b < hold.main.size(); ++b)
        still = still && hold.main[b] == 2.5;
    gss::InstrumentSettings moving = base;
    moving.playheadMode = gss::PlayheadMode::retrigger;
    const double retriggered = dominantHz (playLive (asset, layouts, moving, 2.2, 3.0, none).left, sr);
    moving.grains.speed = 0.0;
    const bool asSpeed0 = playLive (asset, layouts, moving, 2.2, 3.0, none).left == hold.left;
    const LiveRun holdGrains = playLive (asset, layouts, grains, 2.2, 3.0, none);
    const double grainsEarly = meanHz (upTo (holdGrains.left, 0.9), sr, 300.0, 370.0), grainsLate = meanHz (holdGrains.left, sr, 300.0, 370.0);
    std::printf ("  hold: tiles %.2f Hz up to 0.9 s, %.2f up to 2.2 s (the tone %.2f; retriggered %.2f), grains %.2f, %.2f (mean); "
                 "the playhead %s, the render %s speed 0's\n", early, late, stepHz (2, false), retriggered, grainsEarly, grainsLate,
                 still ? "stays at the start" : "MOVES", asSpeed0 ? "is" : "IS NOT");
    CHECK (near (early, stepHz (2, false), 2.0) && near (late, stepHz (2, false), 2.0) && retriggered / late > 1.1 && still && asSpeed0);
    CHECK (near (grainsEarly, stepHz (2, false), 8.0) && near (grainsLate, stepHz (2, false), 8.0));

    // Held, then let go at speed 1 after 1 s: from 2.5 s to 3.5 s (the fourth tone heard last).
    const LiveRun go = playLive (asset, layouts, base, 2.0, 3.0, [] (double t, gss::InstrumentSettings& s) {
        if (t >= 1.0)
            s.playheadMode = gss::PlayheadMode::retrigger;
    });
    const double goHz = dominantHz (go.left, sr);
    std::printf ("  let go after 1 s: the playhead at %.3f s (expected 3.5), %.2f Hz (the fourth tone %.2f), %d restarts\n", go.main.back(),
                 goHz, stepHz (3, false), go.stats.restarts);
    CHECK (std::abs (go.main.back() - 3.5) < 0.01 && near (goHz, stepHz (3, false), 2.0) && go.stats.restarts == 0);
    CHECK (std::abs (go.layers.back()[0] - go.main.back()) < 1e-9 && std::abs (go.layers.back()[3] - go.main.back()) < 1e-9);

    // Position moved once, to the seventh tone.
    const LiveRun moved = playLive (asset, layouts, base, 1.6, 3.0, [] (double t, gss::InstrumentSettings& s) {
        if (t >= 0.5)
            s.grains.startSec = 6.5;
    });
    const double movedHz = dominantHz (moved.left, sr);
    std::printf ("  Position moved to 6.5 s: %d restart(s), the playhead at %.3f s, %.2f Hz (the seventh tone %.2f)\n", moved.stats.restarts,
                 moved.main.back(), movedHz, stepHz (6, false));
    CHECK (moved.stats.restarts == 1 && moved.main.back() == 6.5 && near (movedHz, stepHz (6, false), 2.0));

    // Nudged every 100 ms, on noise (its power steady in 30 ms windows, unlike a still tone's):
    // the power through the crossfades against between them.
    std::vector<float> noise (static_cast<std::size_t> (6 * sr));
    std::mt19937 rng (21);
    std::uniform_real_distribution<float> uni (-0.3f, 0.3f);
    for (auto& x : noise)
        x = uni (rng);
    const gss::SlotAsset noiseAsset = stereoAsset (noise, noise, sr);
    gss::InstrumentSettings dense = base;
    dense.grains.shape = 0.3f;
    dense.grains.overlap = 4.0f;
    dense.grains.spraySec = 0.1;
    const double nudgeEvery = 0.1, nudges = 30;
    const auto nudge = [&] (double t, gss::InstrumentSettings& s) {
        s.grains.startSec = 2.0 + 0.001 * std::floor (t / nudgeEvery + 1e-9);
    };
    const LiveRun nudged = playLive (noiseAsset, layouts, dense, 0.2 + nudges * nudgeEvery, 10.0, nudge);
    double through = 0.0, between = 0.0;
    const auto blockAt = [sr] (double t) { return std::ceil (t * sr / 256.0 - 1e-9) * 256.0 / sr; };  // the first block from t
    for (int k = 2; k < nudges; ++k)
    {
        const double at = blockAt (k * nudgeEvery) + latency;  // the new voice due
        through += meanPower (nudged.left, at, at + 0.03, sr);
        between += meanPower (nudged.left, at + 0.045, at + 0.075, sr);
    }
    const double ratio = through / between;
    std::printf ("  nudged every 100 ms: %d restarts, the power through the crossfades %.3f of that between them\n", nudged.stats.restarts, ratio);
    CHECK (nudged.stats.restarts >= static_cast<int> (nudges) - 1 && nudged.stats.restarts <= static_cast<int> (nudges) + 1);
    CHECK (ratio > 0.9 && ratio < 1.12);

    // Moved every block for half a second: the grains start again at most every 40 ms; the tiles
    // only when the last one's crossfade (an FFT window) is over, so they keep their level.
    const auto scrubbing = [] (double t, gss::InstrumentSettings& s) {
        if (t >= 0.2 && t < 0.7)
            s.grains.startSec = 2.5 + t;
    };
    gss::InstrumentSettings grainsOnly = base;
    grainsOnly.grains.shape = 0.3f;
    const LiveRun scrub = playLive (asset, layouts, grainsOnly, 0.8, 3.0, scrubbing);
    const LiveRun scrubTiles = playLive (asset, layouts, base, 0.9, 3.0, scrubbing);
    const double lastKnob = 2.5 + std::ceil (0.7 * sr / 256.0 - 1.0) * 256.0 / sr;  // the last block before 0.7 s
    const double window = static_cast<double> (asset.fftSize) / sr;
    std::printf ("  Position moved every block for 0.5 s: grains %d restarts (at most %d), tiles %d (at most %d); the playhead at %.4f s "
                 "(expected %.4f)\n", scrub.stats.restarts, static_cast<int> (0.5 / 0.04) + 1, scrubTiles.stats.restarts,
                 static_cast<int> (0.5 / (window + 0.01)) + 2, scrub.main.back(), lastKnob);
    CHECK (scrub.stats.restarts >= 10 && scrub.stats.restarts <= static_cast<int> (0.5 / 0.04) + 1);
    CHECK (scrubTiles.stats.restarts >= 2 && scrubTiles.stats.restarts <= static_cast<int> (0.5 / (window + 0.01)) + 2);  // (and one to catch up after)
    CHECK (std::abs (scrub.main.back() - lastKnob) < 1e-9 && std::abs (scrubTiles.main.back() - lastKnob) < 1e-9);
    CHECK (scrub.left == playLive (asset, layouts, grainsOnly, 0.8, 3.0, scrubbing).left);
    // The tiles scrubbed on noise keep their level (a 30 ms crossfade every 40 ms left their
    // overlap-add never full: 8 dB down).
    gss::InstrumentSettings noiseTiles = base;
    noiseTiles.grains.spraySec = 0.1;
    const auto noiseScrub = [] (double t, gss::InstrumentSettings& s) {
        s.grains.startSec = 2.0 + 0.5 * std::min (t, 2.0);
    };
    const double scrubbedPower = meanPower (playLive (noiseAsset, layouts, noiseTiles, 2.2, 3.0, noiseScrub).left, 0.4, 2.2, sr);
    const double steadyPower = meanPower (playLive (noiseAsset, layouts, noiseTiles, 2.2, 3.0, none).left, 0.4, 2.2, sr);
    std::printf ("  tiles scrubbed on noise: %.2f dB against held\n", 10.0 * std::log10 (scrubbedPower / steadyPower));
    CHECK (std::abs (10.0 * std::log10 (scrubbedPower / steadyPower)) < 1.5);

    // A restart in a slow attack (tiles: the old voice fades over a whole window): the power
    // through the crossfade as the note's without the restart (the old voice's envelope runs on).
    gss::InstrumentSettings slow = noiseTiles;
    slow.attackSec = 2.0;
    slow.playheadMode = gss::PlayheadMode::hold;
    const auto nudgeOnce = [] (double t, gss::InstrumentSettings& s) {
        if (t >= 0.2)
            s.grains.startSec = 2.001;
    };
    const LiveRun attackRestart = playLive (noiseAsset, layouts, slow, 0.6, 3.0, nudgeOnce);
    const LiveRun attackPlain = playLive (noiseAsset, layouts, slow, 0.6, 3.0, none);
    const double from = blockAt (0.2) + latency, upto = from + static_cast<double> (asset.fftSize) / sr;
    const double attackDb = 10.0 * std::log10 (meanPower (attackRestart.left, from, upto, sr) / meanPower (attackPlain.left, from, upto, sr));
    std::printf ("  a restart 0.2 s into a 2 s attack: %d restart(s), the crossfade %.2f dB against no restart\n", attackRestart.stats.restarts,
                 attackDb);
    CHECK (attackRestart.stats.restarts == 1 && std::abs (attackDb) < 0.6);

    // The release made longer while it runs.
    gss::InstrumentSettings shortRelease = base;
    shortRelease.releaseSec = 0.2;
    const LiveRun cut = playLive (asset, layouts, shortRelease, 1.0, 0.5, none);
    const LiveRun longer = playLive (asset, layouts, shortRelease, 1.0, 0.5, [] (double t, gss::InstrumentSettings& s) {
        if (t >= 0.6)
            s.releaseSec = 2.0;
    });
    const double cutTail = meanPower (cut.left, 0.8, 1.0, sr), longerTail = meanPower (longer.left, 0.8, 1.0, sr);
    std::printf ("  release 0.2 s made 2 s during it: power 0.8..1 s %.2e (kept at 0.2 s: %.2e)\n", longerTail, cutTail);
    CHECK (cutTail == 0.0 && longerTail > 1e-4);

    // Grain settings live (length, density, spray, envelope, its randoms, protection, sustain):
    // no restart, and the sound changes from when they do.
    const auto grainChange = [] (double t, gss::InstrumentSettings& s) {
        if (t >= 0.5)
        {
            s.grains.lengthScale = 2.0;
            s.grains.overlap = 4.0f;
            s.grains.spraySec = 0.2;
            s.grains.skew = 0.8f;
            s.grains.volumeRandomDb = 6.0f;
            s.grains.reverseProbability = 0.5f;
            s.transientProtect = 0.5f;
            s.sustain = 0.7f;
        }
    };
    gss::InstrumentSettings both = base;
    both.grains.shape = 0.5f;  // grains and tiles
    const LiveRun plainRun = playLive (asset, layouts, both, 1.0, 3.0, none);
    const LiveRun changed = playLive (asset, layouts, both, 1.0, 3.0, grainChange);
    const LiveRun changedAgain = playLive (asset, layouts, both, 1.0, 3.0, grainChange);
    const auto before = static_cast<std::ptrdiff_t> (0.5 * sr);
    const bool sameBefore = std::equal (plainRun.left.begin(), plainRun.left.begin() + before, changed.left.begin());
    const bool differsAfter = ! std::equal (plainRun.left.begin() + before, plainRun.left.end(), changed.left.begin() + before);
    std::printf ("  grain settings changed at 0.5 s: %d restarts, the same before %s, different after %s, repeats %s\n",
                 changed.stats.restarts, sameBefore ? "yes" : "NO", differsAfter ? "yes" : "NO",
                 changed.left == changedAgain.left ? "yes" : "NO");
    CHECK (changed.stats.restarts == 0 && sameBefore && differsAfter && changed.left == changedAgain.left);

    // Snap strength turned up at 0.5 s.
    const auto snapUp = [] (double t, gss::InstrumentSettings& s) {
        if (t >= 0.5)
            s.snapStrength = 1.0f;
    };
    const LiveRun tilesSnap = playLive (asset, layouts, base, 1.5, 3.0, snapUp);
    const LiveRun heldSnap = playLive (asset, layouts, grains, 1.5, 3.0, snapUp);
    // Moving at speed 1 without spray (the grains in phase: an exact pitch), in the fourth tone
    // throughout, the strength turned up at 0.05 s.
    gss::InstrumentSettings sliding = grains;
    sliding.playheadMode = gss::PlayheadMode::retrigger;
    sliding.grains.startSec = 3.05;
    sliding.grains.speed = 1.0;
    sliding.grains.spraySec = 0.0;
    sliding.grains.lengthScale = 1.0f;
    const auto snapSoon = [] (double t, gss::InstrumentSettings& s) {
        if (t >= 0.05)
            s.snapStrength = 1.0f;
    };
    const LiveRun slideSnap = playLive (asset, layouts, sliding, 0.9, 3.0, snapSoon);
    const LiveRun slidePlain = playLive (asset, layouts, sliding, 0.9, 3.0, none);
    const double tilesHz = dominantHz (tilesSnap.left, sr), heldHz = meanHz (heldSnap.left, sr, 300.0, 370.0);
    const double slideHz = dominantHz (slideSnap.left, sr), slidePlainHz = dominantHz (slidePlain.left, sr);
    std::printf ("  snap strength 0 -> 100 %% at 0.5 s: tiles %.2f Hz (snapped %.2f), %d restarts; grains held %.2f (mean), %d restart(s); "
                 "grains moving %.2f (%.2f; unsnapped %.2f, as it was %.2f), %d restarts\n", tilesHz, stepHz (2, true), tilesSnap.stats.restarts,
                 heldHz, heldSnap.stats.restarts, slideHz, stepHz (3, true), stepHz (3, false), slidePlainHz, slideSnap.stats.restarts);
    CHECK (near (tilesHz, stepHz (2, true), 2.0) && tilesSnap.stats.restarts == 0);
    CHECK (near (heldHz, stepHz (2, true), 8.0) && heldSnap.stats.restarts == 0 && heldSnap.stats.againFrames > 0);
    CHECK (slideSnap.stats.againFrames == 0 && tilesSnap.stats.againFrames == 0);
    // Moved every block for half a second (up, down, and up to stay), the grains held.
    const auto snapSwept = [] (double t, gss::InstrumentSettings& s) {
        s.snapStrength = t < 0.5 ? 0.0f : t < 1.0 ? 0.5f - 0.5f * static_cast<float> (std::cos (6.283185307179586 * 3.0 * (t - 0.5))) : 1.0f;
    };
    const LiveRun sweptSnap = playLive (asset, layouts, grains, 2.5, 3.0, snapSwept);
    const double sweptHz = meanHz (sweptSnap.left, sr, 300.0, 370.0);
    const bool sweptRepeats = sweptSnap.left == playLive (asset, layouts, grains, 2.5, 3.0, snapSwept).left;
    std::printf ("  snap strength moved every block from 0.5 to 1 s, then 100 %%, grains held: %.2f Hz (snapped %.2f), %d restarts, "
                 "%lld frames rendered again (the one step: %lld), %lld at once, %d grains held; repeats %s\n", sweptHz, stepHz (2, true),
                 sweptSnap.stats.restarts, static_cast<long long> (sweptSnap.stats.againFrames),
                 static_cast<long long> (heldSnap.stats.againFrames), static_cast<long long> (sweptSnap.stats.fillFrames),
                 sweptSnap.stats.heldGrains, sweptRepeats ? "yes" : "NO");
    CHECK (near (sweptHz, stepHz (2, true), 8.0) && sweptSnap.stats.restarts == 0 && sweptSnap.stats.againFrames > heldSnap.stats.againFrames);
    CHECK (sweptSnap.stats.heldGrains == 0 && sweptRepeats);
    CHECK (near (slideHz, stepHz (3, true), 3.0) && near (slidePlainHz, stepHz (3, false), 3.0) && slideSnap.stats.restarts == 0);

    // The layers drawn apart: their playheads apart, each its own group (random speeds turned up
    // live: they carry on). All on the main playhead, one group: random speeds take a restart.
    gss::InstrumentSettings spread = base;
    spread.playheadMode = gss::PlayheadMode::retrigger;
    const auto speedsUp = [] (double t, gss::InstrumentSettings& s) {
        if (t >= 0.3)
            s.layerRandom.speedOctaves = 1.0;
    };
    const LiveRun together = playLive (asset, layouts, spread, 0.5, 3.0, speedsUp);
    spread.layerRandom.offsetSec = 0.5;
    const LiveRun apart = playLive (asset, layouts, spread, 0.5, 3.0, speedsUp);
    const auto& at = apart.layers[apart.layers.size() / 2];
    std::printf ("  layers drawn 0.5 s apart: %.3f %.3f %.3f %.3f s (main %.3f); random speeds turned up: %d restart(s), "
                 "on the main playhead %d\n", at[0], at[1], at[2], at[3], apart.main[apart.main.size() / 2], apart.stats.restarts,
                 together.stats.restarts);
    CHECK (at[0] != at[1] && at[1] != at[2] && at[2] != at[3] && apart.stats.restarts == 0 && together.stats.restarts == 1);
}

// Where the audio thread's time went (Instrument::Stats, benchmarks: counted only). A held note
// with nothing changing: no frames needed at once, no changes, no restarts. The spray jumped up
// at 0.5 s: a continuous change (counted), and the frames its grains then reach rendered in
// render() (counted, with their time: a few a block since 2026-11-12, the frames ahead or at
// once, testReachCatchUp). Position moved: a restart (its time counted). The parts stay within
// the whole.
void testWorkCounters()
{
    const int sr = 48000;
    const gss::SlotAsset asset = stepsAsset (sr, 10);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    gss::InstrumentSettings s;
    s.grains.shape = 0.3f;  // the time-domain grains
    s.grains.startSec = 4.5;
    s.grains.spraySec = 0.01;
    s.playheadMode = gss::PlayheadMode::hold;
    const auto none = [] (double, gss::InstrumentSettings&) {};
    const auto sprayUp = [] (double t, gss::InstrumentSettings& set) {
        if (t >= 0.5)
            set.grains.spraySec = 0.3;
    };
    const auto moved = [] (double t, gss::InstrumentSettings& set) {
        if (t >= 0.5)
            set.grains.startSec = 6.5;
    };
    const auto within = [] (const gss::Instrument::Stats& w) {
        const double slack = 0.05;  // ms (the clock's steps)
        return w.renderMs > 0.0 && w.voicesMs > 0.0 && w.grainMs > 0.0 && w.fadingMs >= 0.0 && w.fadingMs <= w.voicesMs
            && w.liveMs + w.voicesMs + w.helpMs <= w.renderMs + slack && w.changeMs + w.restartMs <= w.liveMs + slack
            && w.changeWaitMs <= w.changeMs + slack && w.fillMs + w.aheadMs + w.grainMs + w.readyMs <= w.voicesMs + slack
            && w.fillMs >= 0.0 && w.aheadMs >= 0.0 && w.waitMs >= 0.0 && w.readyMs >= 0.0 && w.helpMs >= 0.0;
    };
    const LiveRun still = playLive (asset, layouts, s, 1.0, 3.0, none);
    const LiveRun wider = playLive (asset, layouts, s, 1.0, 3.0, sprayUp);
    const LiveRun again = playLive (asset, layouts, s, 1.0, 3.0, moved);
    const auto line = [] (const char* name, const gss::Instrument::Stats& w) {
        std::printf ("  %s: render %.2f ms (voices %.2f, of them fading %.2f; controls %.2f: %d changes %.2f, restarts %.2f); frames at once %lld "
                     "(%.2f ms), ahead here %lld (%.2f ms), grains %.2f ms, %d restart(s)\n", name, w.renderMs, w.voicesMs, w.fadingMs, w.liveMs,
                     w.changes, w.changeMs, w.restartMs, static_cast<long long> (w.fillFrames), w.fillMs, static_cast<long long> (w.aheadFrames),
                     w.aheadMs, w.grainMs, w.restarts);
    };
    line ("nothing changing", still.stats);
    line ("the spray 0.01 -> 0.3 s at 0.5 s", wider.stats);
    line ("Position moved at 0.5 s", again.stats);
    CHECK (within (still.stats) && within (wider.stats) && within (again.stats));
    CHECK (still.stats.fillFrames == 0 && still.stats.fillMs == 0.0 && still.stats.changes == 0 && still.stats.changeMs == 0.0
           && still.stats.restarts == 0 && still.stats.restartMs == 0.0 && still.stats.fadingMs == 0.0);
    CHECK (wider.stats.changes == 1 && wider.stats.changeMs > 0.0 && wider.stats.fillFrames + wider.stats.aheadFrames > 0
           && wider.stats.fillMs + wider.stats.aheadMs > 0.0 && wider.stats.restarts == 0 && wider.stats.restartMs == 0.0);
    CHECK (again.stats.restarts == 1 && again.stats.restartMs > 0.0 && again.stats.fadingMs > 0.0 && again.stats.fillFrames == 0);
    // (no helpers here: every new voice's streams are filled where it is set up, the restart's within its time)
    CHECK (still.stats.fillsHere == 1 && wider.stats.fillsHere == 1 && again.stats.fillsHere == 2);
    // Counted only: the same samples as ever (a second run of each, sample for sample).
    CHECK (wider.left == playLive (asset, layouts, s, 1.0, 3.0, sprayUp).left && again.left == playLive (asset, layouts, s, 1.0, 3.0, moved).left);
}

struct ReachRun
{
    std::vector<float> left;
    std::vector<int> frames;            // each block's time-domain frames rendered on the audio thread
    std::vector<int> held;              // the grains held at their stream's edge (Stats::heldGrains) by each block's end
    std::vector<gss::Particle> grains;  // every time-domain grain told (stamp: the second its block began at)
    gss::Instrument::Stats stats;
};

// One held note (key 60) in blocks of `block`, the settings changed before each block by
// change (seconds into the render, settings); after each block, the frames it rendered.
template <typename Change>
ReachRun playReach (const gss::SlotAsset& asset, const gss::TimeBandLayoutTable& layouts, gss::InstrumentSettings s, double seconds, int block,
                    gss::RealtimeWorkers* helpers, Change change)
{
    struct Told final : gss::ParticleSink
    {
        std::vector<gss::Particle> got;
        double now = 0.0;
        void add (const gss::Particle& p) noexcept override
        {
            if (p.kind == gss::Particle::Kind::grain && got.size() < got.capacity())
            {
                got.push_back (p);
                got.back().stamp = now;
            }
        }
    };
    const int sr = asset.sampleRate;
    gss::Instrument instrument;
    instrument.prepare (asset, layouts, helpers);
    instrument.setOffline (true);
    Told told;
    told.got.reserve (200000);
    instrument.setParticleSink (&told);
    const auto total = static_cast<std::int64_t> (seconds * sr);
    ReachRun run;
    run.left.assign (static_cast<std::size_t> (total), 0.0f);
    std::vector<float> right (run.left.size(), 0.0f);
    std::int64_t before = 0;
    for (std::int64_t at = 0; at < total; at += block)
    {
        told.now = static_cast<double> (at) / sr;
        change (told.now, s);
        instrument.setSettings (s);
        const int n = static_cast<int> (std::min<std::int64_t> (block, total - at));
        if (at == 0)
            instrument.noteOn (60, 0, 1.0f, 0);
        instrument.render (run.left.data() + at, right.data() + at, n);
        const gss::Instrument::Stats now = instrument.stats();
        run.frames.push_back (static_cast<int> (now.fillFrames + now.aheadFrames - before));
        run.held.push_back (now.heldGrains);
        before = now.fillFrames + now.aheadFrames;
    }
    run.stats = instrument.stats();
    run.grains = std::move (told.got);
    return run;
}

// A reading range grown while a note sounds (ARCHITECTURE 13.12: the spray, the grains' length or
// the speed turned up by a control or its automation). The frames the grains then reach are not
// all rendered in the block of the change (as many as 387 in one block of 5.3 ms, measured): the
// range the grains read grows as fast as the frames are rendered, a few a block, and is all there
// about as many seconds later as it grew by. Meanwhile no grain is lost: as many a second, as long
// as after; those that reach past what is rendered are held at its edge (counted: heldGrains, none
// before the change, none once the range is all there). Held and moving playheads, blocks longer than a piece (their frames counted at once),
// the spray turned down and up again (nothing to render: all there at once), with helpers the
// same samples, and twice the same.
void testReachCatchUp()
{
    const int sr = 48000;
    const gss::SlotAsset asset = stepsAsset (sr, 10);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    const double jumpAt = 0.5, startSec = 3.0;
    const float shape = 0.3f;  // the time-domain grains
    float baseMs = 0.0f, semitones = 0.0f;
    gss::shapeDims (shape, baseMs, semitones);
    struct Case
    {
        const char* name;
        bool hold;
        int block;
        double speed, speedTo;
        double spray, sprayTo;
        float length, lengthTo;  // (the length's scale)
        double seconds;
        bool keeps;  // the grains as long while the range grows as after
    };
    const Case cases[] = { { "held, spray 0.01 -> 0.4 s", true, 256, 1.0, 1.0, 0.01, 0.4, 1.0f, 1.0f, 1.8, true },
                           { "held, spray 0.01 -> 0.4 s, blocks of 1024", true, 1024, 1.0, 1.0, 0.01, 0.4, 1.0f, 1.0f, 1.8, true },
                           { "moving, grains x1 -> x4", false, 256, 1.0, 1.0, 0.02, 0.02, 1.0f, 4.0f, 2.2, true },
                           { "moving, long grains, speed 0.5 -> 3", false, 256, 0.5, 3.0, 0.02, 0.02, 4.0f, 4.0f, 2.0, true },
                           // (held: the stream has nothing before the note's first frame, so a grain made
                           // longer than fits what is rendered so far is cut to it while the range grows)
                           { "held, grains x1 -> x4", true, 256, 1.0, 1.0, 0.02, 0.02, 1.0f, 4.0f, 2.2, false } };
    const auto settingsOf = [&] (const Case& c) {
        gss::InstrumentSettings s;
        s.grains.shape = shape;
        s.grains.startSec = startSec;
        s.grains.speed = c.speed;
        s.grains.spraySec = c.spray;
        s.grains.lengthScale = c.length;
        s.playheadMode = c.hold ? gss::PlayheadMode::hold : gss::PlayheadMode::retrigger;
        return s;
    };
    const auto changeOf = [jumpAt] (const Case& c) {
        return [c, jumpAt] (double t, gss::InstrumentSettings& s) {
            if (t >= jumpAt)
            {
                s.grains.speed = c.speedTo;
                s.grains.spraySec = c.sprayTo;
                s.grains.lengthScale = c.lengthTo;
            }
        };
    };
    // How far past the playhead the grains read (GrainEngine::latestSourceSecond), seconds.
    const auto reachOf = [&] (bool hold, double speed, double spray, float length) {
        const double seconds = baseMs / 1000.0 * length, v = hold ? 0.0 : speed;
        return spray + seconds * (1.0 + gss::GrainSettings {}.lengthJitter) - (1.0 - v) * seconds / 2.0;
    };
    const int layers = asset.numLayers, hop = asset.hop;
    for (const Case& c : cases)
    {
        const ReachRun run = playReach (asset, layouts, settingsOf (c), c.seconds, c.block, nullptr, changeOf (c));
        const double grew = reachOf (c.hold, c.speedTo, c.sprayTo, c.lengthTo) - reachOf (c.hold, c.speed, c.spray, c.length);
        const double arrive = jumpAt + 1.25 * grew + 0.15, speedAfter = c.hold ? 0.0 : c.speedTo;
        // A piece's frames: the playheads' own (TimeVoice's frames ahead), and the range's growing.
        const int piece = std::min (c.block, 512), pieces = (c.block + 511) / 512;
        const int steady = speedAfter > 0.0 ? std::max (1, static_cast<int> (std::ceil (layers * std::min (4.0, speedAfter) * piece / hop))) : 0;
        const int growing = std::max (1, static_cast<int> (std::ceil (layers * static_cast<double> (piece) / hop)));
        const int bound = pieces * (steady + growing) + 1;
        const auto blockAt = [&] (double sec) { return static_cast<std::size_t> (std::ceil (sec * sr / c.block)); };
        const std::size_t first = blockAt (jumpAt), arrived = blockAt (arrive);
        int most = 0, mostLater = 0, mostArrived = 0, sum = 0;
        for (std::size_t i = first; i < run.frames.size(); ++i)
        {
            most = std::max (most, run.frames[i]);
            if (i > first)
                mostLater = std::max (mostLater, run.frames[i]);
            if (i >= arrived)
                mostArrived = std::max (mostArrived, run.frames[i]);
            else
                sum += run.frames[i];
        }
        // The grains told while the range grows, and after: how many a second, how long, the latest read.
        double countGrowing = 0.0, countAfter = 0.0, lengthGrowing = 0.0, lengthAfter = 0.0, latestSoon = -1e9, latestAfter = -1e9;
        for (const gss::Particle& p : run.grains)
        {
            const double end = static_cast<double> (p.sourceSec) + p.spanSec;
            if (p.stamp >= jumpAt && p.stamp < arrive)
            {
                countGrowing += 1.0;
                lengthGrowing += p.lengthSec;
            }
            else if (p.stamp >= arrive)
            {
                countAfter += 1.0;
                lengthAfter += p.lengthSec;
                latestAfter = std::max (latestAfter, end);
            }
            if (p.stamp >= jumpAt && p.stamp < jumpAt + 0.06)
                latestSoon = std::max (latestSoon, end);
        }
        const double rateGrowing = countGrowing / (arrive - jumpAt), rateAfter = countAfter / (c.seconds - arrive);
        const double meanGrowing = lengthGrowing / std::max (1.0, countGrowing), meanAfter = lengthAfter / std::max (1.0, countAfter);
        const double expected = layers * (grew + speedAfter * (arrive - jumpAt)) * sr / hop;
        const int heldBefore = first > 0 ? run.held[first - 1] : 0, heldArrived = run.held[std::min (arrived, run.held.size() - 1)];
        std::printf ("  reach grown (%s): %d layers, by %.3f s; frames in a block: %d at most (the block of the change), %d after it "
                     "(bound %d), %d once all there (after %.2f s); %d frames by then (%.0f expected); grains a second %.0f growing, "
                     "%.0f after; mean length %.3f / %.3f s; latest read %.3f s within 60 ms, %.3f s in the end; %d grains moved; "
                     "held: %d before, %d while growing, %d after\n",
                     c.name, layers, grew, most, mostLater, bound, mostArrived, arrive - jumpAt, sum, expected, rateGrowing, rateAfter,
                     meanGrowing, meanAfter, latestSoon - startSec, latestAfter - startSec, run.stats.displacedGrains, heldBefore,
                     heldArrived - heldBefore, run.stats.heldGrains - heldArrived);
        // Held at the edge only while the range grows.
        CHECK (heldBefore == 0 && heldArrived > 0 && run.stats.heldGrains == heldArrived);
        // (a speed's change too: what the faster playhead reads further is owed like the rest)
        CHECK (most <= bound && mostLater <= bound);
        CHECK (mostArrived <= pieces * steady + 1 && sum >= 0.8 * expected && sum <= 1.3 * expected + layers);
        CHECK (run.stats.restarts == 0 && run.stats.changes == 1);
        // No grain lost while the range grows (longer grains: one more of each source at first, its
        // next due by the shorter ones' gap), and none cut short where the stream has the source.
        CHECK (rateGrowing >= 0.8 * rateAfter && rateAfter > 50.0);
        if (c.keeps)
            CHECK (meanGrowing >= 0.9 * meanAfter);
        if (c.sprayTo != c.spray)  // (held: the playhead stays at startSec) not yet wide at first, wide in the end
            CHECK (latestSoon - startSec < 0.75 * c.sprayTo && latestAfter - startSec > 0.8 * c.sprayTo);
        // (blocks of 1024: the instrument renders them in pieces of 512 at most, each planned
        // ahead as a block of its own: twice a piece's frames, within the bound above)
    }

    // The spray turned down, then up again: what it reaches was rendered when the note began.
    gss::InstrumentSettings wide = settingsOf (cases[0]);
    wide.grains.spraySec = 0.4;
    const auto downAndUp = [] (double t, gss::InstrumentSettings& s) { s.grains.spraySec = t >= 0.5 && t < 0.7 ? 0.01 : 0.4; };
    const ReachRun back = playReach (asset, layouts, wide, 1.2, 256, nullptr, downAndUp);
    int rendered = 0;
    double latest = -1e9;
    for (std::size_t i = static_cast<std::size_t> (0.4 * sr / 256); i < back.frames.size(); ++i)
        rendered += back.frames[i];
    for (const gss::Particle& p : back.grains)
        if (p.stamp >= 0.7)
            latest = std::max (latest, static_cast<double> (p.sourceSec) + p.spanSec);
    std::printf ("  reach grown (held, spray 0.4 -> 0.01 -> 0.4 s): %d frames rendered from 0.4 s on; latest read %.3f s after it is up again; "
                 "%d grains held\n", rendered, latest - startSec, back.stats.heldGrains);
    CHECK (rendered == 0 && latest - startSec > 0.8 * 0.4 && back.stats.changes == 2 && back.stats.heldGrains == 0);

    // Turned up again before the first step is all there, and a moving playhead's spray down and
    // up: what is owed adds up, still a few frames a block, and all of it there in the end.
    struct Steps
    {
        const char* name;
        bool hold;
        double a, b, c;  // the spray: a until 0.5 s, b until 0.55 s, c from then on
    };
    for (const Steps& st : { Steps { "held, spray 0.01 -> 0.2 -> 0.4 s", true, 0.01, 0.2, 0.4 }, Steps { "moving, spray 0.4 -> 0.01 -> 0.4 s", false, 0.4, 0.01, 0.4 } })
    {
        gss::InstrumentSettings from = settingsOf (cases[0]);
        from.playheadMode = st.hold ? gss::PlayheadMode::hold : gss::PlayheadMode::retrigger;
        from.grains.spraySec = st.a;
        const ReachRun stepped = playReach (asset, layouts, from, 1.8, 256, nullptr,
                                            [st] (double t, gss::InstrumentSettings& s) { s.grains.spraySec = t < 0.5 ? st.a : t < 0.55 ? st.b : st.c; });
        const int steadyHere = st.hold ? 0 : std::max (1, static_cast<int> (std::ceil (layers * 256.0 / hop)));
        const int allowed = steadyHere + std::max (1, static_cast<int> (std::ceil (layers * 256.0 / hop))) + 1;
        int mostStepped = 0;
        double latestStepped = -1e9;
        for (std::size_t i = static_cast<std::size_t> (0.4 * sr / 256); i < stepped.frames.size(); ++i)
            mostStepped = std::max (mostStepped, stepped.frames[i]);
        for (const gss::Particle& p : stepped.grains)
            if (p.stamp >= 1.3)
                latestStepped = std::max (latestStepped, static_cast<double> (p.sourceSec) + p.spanSec - (st.hold ? 0.0 : p.stamp));
        std::printf ("  reach grown (%s): %d frames in a block at most from 0.4 s on (bound %d); latest read %.3f s past the playhead in the end; "
                     "%d grains held\n", st.name, mostStepped, allowed, latestStepped - startSec, stepped.stats.heldGrains);
        CHECK (mostStepped <= allowed && latestStepped - startSec > 0.8 * st.c && stepped.stats.changes == 2 && stepped.stats.restarts == 0);
    }

    // Turned up between a voice's fill and its first block (a note-on; a restart's new voice:
    // Position moved, the spray up a block later, as the new voice takes over): what the fill
    // did not cover is owed like any other jump, not all rendered in the voice's first block
    // (measured before: 30 frames a stream, 257 in one block).
    struct Fresh
    {
        const char* name;
        bool restart;
    };
    for (const Fresh& f : { Fresh { "held, spray 0.01 -> 0.4 s a block after the note-on", false },
                            Fresh { "held, Position moved, spray 0.01 -> 0.4 s a block later", true } })
    {
        const double moveAt = f.restart ? 0.5 : 0.0, wideAt = moveAt + 256.0 / sr, moved = f.restart ? 0.5 : 0.0;
        const ReachRun fresh = playReach (asset, layouts, settingsOf (cases[0]), 1.6, 256, nullptr, [=] (double t, gss::InstrumentSettings& s) {
            if (f.restart && t >= moveAt)
                s.grains.startSec = startSec + moved;
            if (t >= wideAt)
                s.grains.spraySec = 0.4;
        });
        const int allowed = std::max (1, static_cast<int> (std::ceil (layers * 256.0 / hop))) + 1;
        int mostFresh = 0;
        double latestFresh = -1e9;
        for (const int frames : fresh.frames)
            mostFresh = std::max (mostFresh, frames);
        for (const gss::Particle& p : fresh.grains)
            if (p.stamp >= 1.2)
                latestFresh = std::max (latestFresh, static_cast<double> (p.sourceSec) + p.spanSec);
        std::printf ("  reach grown (%s): %d frames in a block at most (bound %d); latest read %.3f s past the playhead in the end; "
                     "%d grains held, %d restarts\n", f.name, mostFresh, allowed, latestFresh - startSec - moved, fresh.stats.heldGrains,
                     fresh.stats.restarts);
        CHECK (mostFresh <= allowed && latestFresh - startSec - moved > 0.8 * 0.4 && fresh.stats.heldGrains > 0
               && fresh.stats.restarts == (f.restart ? 1 : 0));
    }

    // With helpers the same samples (offline), and twice the same.
    gss::RealtimeWorkers three;
    three.start (3);
    for (const Case& c : { cases[0], cases[3], cases[4] })
    {
        const ReachRun alone = playReach (asset, layouts, settingsOf (c), 1.2, 256, nullptr, changeOf (c));
        const ReachRun helped = playReach (asset, layouts, settingsOf (c), 1.2, 256, &three, changeOf (c));
        const ReachRun again = playReach (asset, layouts, settingsOf (c), 1.2, 256, nullptr, changeOf (c));
        double peak = 0.0;
        for (float v : alone.left)
            peak = std::fmax (peak, std::abs (static_cast<double> (v)));
        std::printf ("  reach grown (%s): 3 helpers %s the render alone, a second render %s (peak %.2f)\n", c.name,
                     helped.left == alone.left ? "identical to" : "DIFFER FROM", again.left == alone.left ? "identical" : "DIFFERS", peak);
        CHECK (helped.left == alone.left && again.left == alone.left && peak > 0.01);
    }
}

// A tile frame in steps (ARCHITECTURE 13.13: the audio thread's own frames ahead, a slice a
// block). beginFrame() and continueFrame() up to a growing share of the frame's work give the
// frame renderFrame() gives, bit for bit (the output, every send, the frame's powers), however
// the slices fall; frameDone() only rises, to 1 with the frame whole, and is never behind what
// was asked; an eighth more asked for is never much more than an eighth done. Modern with the
// room's sends, clouds and prism copies; Classic; wide and narrow bands; the snap strength
// changed between frames. A frame begun and never heard (its note over: the make-up history put
// back, then the next start()) leaves nothing behind, however far it got.
void testTileFrameSteps()
{
    const int sr = 48000;
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 6.0);
    const auto hop = static_cast<std::size_t> (asset.hop);
    const int numOut = 2 + 2 * gss::room::numSends;
    struct Out
    {
        std::vector<std::vector<float>> ch;  // left, right, then the sends' pairs
        std::vector<float*> sends;
        Out (int channels, std::size_t n) : ch (static_cast<std::size_t> (channels), std::vector<float> (n, 0.0f))
        {
            for (std::size_t i = 2; i < ch.size(); ++i)
                sends.push_back (ch[i].data());
        }
        void clear()
        {
            for (auto& c : ch)
                std::fill (c.begin(), c.end(), 0.0f);
        }
    };
    const auto differ = [&] (const Out& a, const Out& b, const gss::TileEngine& x, const gss::TileEngine& y) {
        for (std::size_t i = 0; i < a.ch.size(); ++i)
            if (std::memcmp (a.ch[i].data(), b.ch[i].data(), hop * sizeof (float)) != 0)
                return true;
        const std::size_t powerBytes = static_cast<std::size_t> (asset.numBins) * sizeof (float);
        return std::memcmp (x.framePower (0), y.framePower (0), powerBytes) != 0 || std::memcmp (x.framePower (1), y.framePower (1), powerBytes) != 0;
    };
    gss::PlayheadCurves curves;
    curves.offset.tilt = 0.5f;
    curves.speed.tilt = 0.3f;
    struct Case
    {
        const char* name;
        gss::TileSettings s;
    };
    std::vector<Case> cases;
    {
        gss::TileSettings s = tileSettings (0.8f, 2, 0.7f);
        s.startSec = 2.0;
        s.spraySec = 0.2;
        for (std::size_t k = 0; k < s.places.size(); ++k)
            s.places[k] = { 0.8f * static_cast<float> (std::sin (static_cast<double> (k))), 0.3f + 0.2f * static_cast<float> (k % 3), 0.5f };
        gss::LayerParticle prism;
        prism.prism = gss::PrismChord::thirdFifth;
        prism.prismWidth = 1.0f;
        prism.prismAmount = 1.0f;
        s.particles[1] = s.particles[4] = prism;
        s.room.fog.thicken = 0.8f;
        s.room.strings.amount = 0.6f;
        s.room.panes[0] = { 1.0f, 0.0f, 0.5f, 0.5f, gss::GlassColour::a };
        cases.push_back ({ "Modern, the room, clouds, prism", s });
        s = tileSettings (0.6f, 1, 1.0f);
        s.startSec = 2.0;
        s.curves.curves = &curves;
        cases.push_back ({ "Classic", s });
        s = tileSettings (1.0f, 0, 1.0f);
        s.startSec = 2.0;
        cases.push_back ({ "Modern, the widest bands", s });
        s = tileSettings (0.45f, -1, 0.5f);
        s.startSec = 2.0;
        s.speed = 2.0;
        cases.push_back ({ "Modern, narrow bands, fast", s });
    }
    for (const Case& c : cases)
    {
        gss::TileEngine whole, stepped;
        whole.prepare (asset, 6);
        stepped.prepare (asset, 6);
        whole.start (c.s, 77);
        stepped.start (c.s, 77);
        Out a (numOut, hop), b (numOut, hop);
        int mismatches = 0, badProgress = 0, calls = 0, eighthFrames = 0, eighthCalls = 0;
        double mostAtOnce = 0.0, peak = 0.0, sendPeak = 0.0;
        for (int f = 0; f < 60; ++f)
        {
            if (f == 20 || f == 41)
            {
                const float strength = f == 20 ? 0.3f : 0.9f;
                whole.setSnapStrength (strength);
                stepped.setSnapStrength (strength);
            }
            a.clear();
            b.clear();
            whole.renderFrame (a.ch[0].data(), a.ch[1].data(), a.sends.data());
            if (f % 4 == 3)  // (whole frames and frames in steps, one after the other)
                stepped.renderFrame (b.ch[0].data(), b.ch[1].data(), b.sends.data());
            else
            {
                badProgress += stepped.frameDone() != 1.0;  // (none open)
                stepped.beginFrame();
                badProgress += stepped.frameDone() != 0.0;
                double asked = 0.0, done = 0.0;
                bool finished = false;
                for (int k = 0; ! finished && k < 1000; ++k)
                {
                    const double more = f % 4 == 0 ? 0.125 : (f % 4 == 1 ? (k % 2 == 0 ? 0.01 : 0.37) : 1.0);
                    asked = std::min (1.0, asked + more);
                    finished = stepped.continueFrame (b.ch[0].data(), b.ch[1].data(), b.sends.data(), asked);
                    const double now = stepped.frameDone();
                    badProgress += now < done || now > 1.0 || finished != (now >= 1.0) || now + 1e-6 < asked;
                    if (f % 4 == 0)
                    {
                        mostAtOnce = std::max (mostAtOnce, now - done);
                        ++eighthCalls;
                    }
                    done = now;
                    ++calls;
                }
                eighthFrames += f % 4 == 0;
                badProgress += ! finished;
                badProgress += ! stepped.continueFrame (b.ch[0].data(), b.ch[1].data(), b.sends.data(), 1.0);  // (none open: nothing, whole)
            }
            mismatches += differ (a, b, whole, stepped);
            for (std::size_t i = 0; i < hop; ++i)
                peak = std::fmax (peak, std::abs (static_cast<double> (a.ch[0][i])));
            for (std::size_t k = 2; k < a.ch.size(); ++k)
                for (std::size_t i = 0; i < hop; ++i)
                    sendPeak = std::fmax (sendPeak, std::abs (static_cast<double> (a.ch[k][i])));
        }
        std::printf ("  tile frames in steps (%s, %d bands): %d of 60 frames differ from whole ones, %d bad progress reports; an eighth more asked: "
                     "%.3f of a frame at most in one call, %.1f calls a frame; peak %.3f, sends %.3f\n",
                     c.name, stepped.numBands(), mismatches, badProgress, mostAtOnce, static_cast<double> (eighthCalls) / std::max (1, eighthFrames), peak,
                     sendPeak);
        CHECK (mismatches == 0 && badProgress == 0 && calls > 0);
        CHECK (peak > 0.001 && (sendPeak > 0.0) == c.s.room.on());
        CHECK (mostAtOnce <= 0.35 && eighthCalls == 8 * eighthFrames);
    }
    // Begun and never heard: nothing of it (0), a part, all of it.
    for (double part : { 0.0, 0.4, 1.0 })
    {
        gss::TileEngine dropped, ref;
        for (gss::TileEngine* e : { &dropped, &ref })
        {
            e->prepare (asset, 6);
            e->start (cases[0].s, 5);
        }
        Out a (numOut, hop), b (numOut, hop);
        int mismatches = 0;
        const auto both = [&] (int frames) {
            for (int f = 0; f < frames; ++f)
            {
                a.clear();
                b.clear();
                dropped.renderFrame (a.ch[0].data(), a.ch[1].data(), a.sends.data());
                ref.renderFrame (b.ch[0].data(), b.ch[1].data(), b.sends.data());
                mismatches += differ (a, b, dropped, ref);
            }
        };
        both (30);
        const double ratio = dropped.makeUpRatio(), refRatio = ref.makeUpRatio();
        a.clear();
        dropped.beginFrame();
        const bool finished = dropped.continueFrame (a.ch[0].data(), a.ch[1].data(), a.sends.data(), part);
        const double got = dropped.frameDone(), ratioAfter = dropped.makeUpRatio();
        dropped.setMakeUpRatio (ratio);
        gss::TileSettings next = cases[0].s;
        next.steps = -1;
        next.startSec = 3.0;
        dropped.start (next, 6);
        ref.start (next, 6);
        const bool closed = dropped.frameDone() == 1.0;  // (start() forgets the frame)
        both (20);
        std::printf ("  a tile frame begun and never heard (%.0f %% asked, %.0f %% done): the make-up history %.4f (%.4f after it), put back; "
                     "%d frames of the next note differ from an engine that never began it\n",
                     100.0 * part, 100.0 * got, ratio, ratioAfter, mismatches);
        CHECK (ratio > 0.0 && ratio == refRatio && finished == (part >= 1.0) && closed && mismatches == 0);
    }
}

// The tiles' frames ahead with no helper to take them (none, or taken back after a slow wait:
// ARCHITECTURE 13.13): asked for a frame ahead and rendered a slice a block, not a whole frame in
// the block before it is needed. A held note in blocks of 256 (an eighth of a frame): after the
// note's first frame no block does more than 0.4 of a frame's work (before: a whole one every
// eighth block), an eighth on average, as many frames in all as were played. The same samples as
// with helpers; with the frames taken back and given out again while the note sounds; and through
// a run of short notes that take voices over with a frame asked for and not heard (a slice of it
// done here, all of it on a helper: neither leaves anything behind), in blocks that divide a
// frame and blocks that do not.
void testTileFramesSpread()
{
    const int sr = 48000;
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 6.0);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    gss::RealtimeWorkers three;
    three.start (3);
    const auto settingsOf = [] (float shape, bool room) {
        gss::InstrumentSettings s;
        s.grains.shape = shape;
        s.grains.startSec = 2.0;
        if (room)
        {
            for (std::size_t k = 0; k < s.places.size(); ++k)
                s.places[k] = { 0.8f * static_cast<float> (std::sin (static_cast<double> (k))), 0.3f + 0.2f * static_cast<float> (k % 3), 0.5f };
            s.room.fog.thicken = 0.8f;
            s.room.panes[0] = { 1.0f, 0.0f, 0.5f, 0.5f, gss::GlassColour::a };
        }
        return s;
    };
    const auto peakOf = [] (const std::vector<float>& x) {
        double peak = 0.0;
        for (float v : x)
            peak = std::fmax (peak, std::abs (static_cast<double> (v)));
        return peak;
    };
    struct Held
    {
        std::vector<float> out;
        std::vector<double> work;  // each block's share of the tiles' frames rendered on the audio thread
        gss::Instrument::Stats stats;
    };
    // mode 0: no helpers; 1: three; 2: three, the frames ahead here from 0.4 to 0.9 s.
    const auto hold = [&] (float shape, int mode, int block) {
        gss::Instrument instrument;
        instrument.prepare (asset, layouts, mode == 0 ? nullptr : &three);
        instrument.setOffline (true);
        instrument.setSettings (settingsOf (shape, false));
        const auto total = static_cast<std::int64_t> (1.5 * sr);
        const std::int64_t back = static_cast<std::int64_t> (0.4 * sr) / block * block, out = static_cast<std::int64_t> (0.9 * sr) / block * block;
        Held h;
        h.out.assign (static_cast<std::size_t> (2 * total), 0.0f);
        double before = 0.0;
        for (std::int64_t at = 0; at < total; at += block)
        {
            if (mode == 2 && at == back)
                instrument.setFramesAheadOnHelpers (false);
            if (mode == 2 && at == out)
                instrument.setFramesAheadOnHelpers (true);
            if (at == 0)
                instrument.noteOn (60, 0, 1.0f, 0);
            const int n = static_cast<int> (std::min<std::int64_t> (block, total - at));
            instrument.render (h.out.data() + at, h.out.data() + total + at, n);
            const double now = instrument.stats().tileWorkHere;
            h.work.push_back (now - before);
            before = now;
        }
        h.stats = instrument.stats();
        return h;
    };
    for (float shape : { 0.8f, 1.0f })
    {
        const int block = 256;
        const Held alone = hold (shape, 0, block), helped = hold (shape, 1, block), flipped = hold (shape, 2, block);
        const std::size_t from = 4;  // (the note's first frame: all of it before the note's first block)
        double most = 0.0, sum = 0.0, first = 0.0;
        for (std::size_t i = 0; i < alone.work.size(); ++i)
        {
            if (i < from)
                first += alone.work[i];
            else
            {
                most = std::max (most, alone.work[i]);
                sum += alone.work[i];
            }
        }
        const double mean = sum / static_cast<double> (alone.work.size() - from), frames = 1.5 * sr / asset.hop;
        std::printf ("  tile frames with no helper, shape %.1f, blocks of %d: %.2f frames' work in the first %d blocks, then %.3f of a frame a block "
                     "(%.3f at most), %.1f frames in all (%.1f played); with helpers %.1f here, taken back for 0.5 s %.1f; 3 helpers %s, taken back and "
                     "given out %s (peak %.2f)\n",
                     shape, block, first, static_cast<int> (from), mean, most, alone.stats.tileWorkHere, frames, helped.stats.tileWorkHere,
                     flipped.stats.tileWorkHere, helped.out == alone.out ? "identical" : "DIFFER", flipped.out == alone.out ? "identical" : "DIFFERS",
                     peakOf (alone.out));
        CHECK (most <= 0.4);
        CHECK (std::abs (mean - static_cast<double> (block) / asset.hop) < 0.02);
        CHECK (std::abs (alone.stats.tileWorkHere - frames) < 2.0);
        CHECK (flipped.stats.tileWorkHere > 8.0);
        CHECK (helped.out == alone.out && flipped.out == alone.out && peakOf (alone.out) > 0.01);
    }
    std::vector<PhraseNote> notes;
    for (int i = 0; i < 24; ++i)
        notes.push_back ({ 60 + (i * 5) % 12, (i * 3) % 7 - 3, 0.05 + 0.06 * i, i % 3 == 0 ? 0.03 : 0.11 });
    for (const bool room : { false, true })
        for (const int block : { 256, 96 })
        {
            struct Run
            {
                std::vector<float> out;
                gss::Instrument::Stats stats;
            };
            const auto phrase = [&] (gss::RealtimeWorkers* helpers, bool here) {
                gss::Instrument instrument;
                instrument.prepare (asset, layouts, helpers);
                instrument.setOffline (true);
                instrument.setSettings (settingsOf (0.8f, room));
                if (here)
                    instrument.setFramesAheadOnHelpers (false);
                Run run;
                run.out = playPhrase (instrument, notes, sr, 1.8, block);
                run.stats = instrument.stats();
                return run;
            };
            const Run alone = phrase (nullptr, false), helped = phrase (&three, false), here = phrase (&three, true);
            std::printf ("  24 short notes%s, blocks of %d: %d notes, %.1f frames of tiles here alone, %.1f with helpers, %.1f with them and taken "
                         "back; 3 helpers %s, taken back %s (peak %.2f)\n",
                         room ? ", the room on" : "", block, alone.stats.notes, alone.stats.tileWorkHere, helped.stats.tileWorkHere,
                         here.stats.tileWorkHere, helped.out == alone.out ? "identical" : "DIFFER", here.out == alone.out ? "identical" : "DIFFERS",
                         peakOf (alone.out));
            CHECK (helped.out == alone.out && here.out == alone.out && peakOf (alone.out) > 0.01 && alone.stats.notes >= 24);
        }
}

// Restarts at the edges: a restart still pending when prepare() runs again does not block the
// next ones; a note released (or a new note started) as a restart is due still ends (no note
// left hanging); reset() in between; global sync wraps every playhead of the restarted note into
// the sample; helpers filling the new voices give the same render offline; the mode switched
// while a note sounds (to hold: the playhead stops; on to global sync: no restart).
void testLiveEdges()
{
    const int sr = 48000, block = 256;
    const gss::SlotAsset asset = stepsAsset (sr, 6);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    gss::InstrumentSettings s;
    s.grains.shape = 0.3f;
    s.grains.startSec = 1.5;
    s.playheadMode = gss::PlayheadMode::hold;
    s.releaseSec = 0.2;
    std::vector<float> l (static_cast<std::size_t> (block)), r (l.size());
    const auto blocks = [&] (gss::Instrument& instrument, int count, double& power) {
        power = 0.0;
        for (int b = 0; b < count; ++b)
        {
            instrument.render (l.data(), r.data(), block);
            for (int i = 0; i < block; ++i)
                power += static_cast<double> (l[static_cast<std::size_t> (i)]) * l[static_cast<std::size_t> (i)];
        }
        return power;
    };
    double power = 0.0;

    // prepare() again with a restart pending.
    gss::Instrument a;
    a.prepare (asset, layouts, nullptr);
    a.setOffline (true);
    a.setSettings (s);
    a.noteOn (60, 0, 1.0f, 0);
    blocks (a, 20, power);
    s.grains.startSec = 2.5;
    a.setSettings (s);
    blocks (a, 1, power);  // the restart queued, due after this block
    const int pendingBefore = a.stats().restarts;
    a.prepare (asset, layouts, nullptr);
    s.grains.startSec = 1.5;
    a.setSettings (s);
    a.noteOn (60, 0, 1.0f, 0);
    blocks (a, 20, power);
    s.grains.startSec = 3.5;
    a.setSettings (s);
    blocks (a, 20, power);
    const int afterPrepare = a.stats().restarts;

    // Released as the restart is due, and released before it (the release restarted).
    const auto endsAfterRelease = [&] (bool offFirst) {
        gss::InstrumentSettings x = s;
        gss::Instrument b;
        b.prepare (asset, layouts, nullptr);
        b.setOffline (true);
        b.setSettings (x);
        b.noteOn (60, 0, 1.0f, 0);
        double p = 0.0;
        blocks (b, 40, p);
        if (offFirst)
        {
            b.noteOff (60, 0);
            blocks (b, 4, p);
        }
        x.grains.startSec = 4.5;
        b.setSettings (x);
        if (! offFirst)
            b.noteOff (60, 0);
        blocks (b, 2, p);
        blocks (b, static_cast<int> (0.6 * sr / block), p);  // the release (0.2 s) and the crossfade are over
        const int restarts = b.stats().restarts;
        blocks (b, 10, p);
        return std::make_pair (restarts, p == 0.0 && b.soundingVoices() == 0);
    };
    const auto [offWithRestarts, offEnds] = endsAfterRelease (false);
    const auto [releaseRestarts, releaseEnds] = endsAfterRelease (true);

    // A new note as the restart is due: the restart goes (the old note is no longer current).
    gss::Instrument c;
    c.prepare (asset, layouts, nullptr);
    c.setOffline (true);
    c.setSettings (s);
    c.noteOn (60, 0, 1.0f, 0);
    blocks (c, 40, power);
    s.grains.startSec = 2.5;
    c.setSettings (s);
    c.noteOn (62, 1, 1.0f, 0);
    blocks (c, 40, power);
    const bool newNoteSounds = power > 0.0 && c.noteHeld();
    c.noteOff (60, 0);  // (the first key let go too)
    c.noteOff (62, 0);
    blocks (c, static_cast<int> (0.8 * sr / block), power);
    blocks (c, 10, power);
    const bool newNoteEnds = power == 0.0 && c.soundingVoices() == 0;
    // reset() with a restart pending: the next Position change starts the note again.
    s.grains.startSec = 1.5;
    c.setSettings (s);
    c.noteOn (60, 0, 1.0f, 0);
    blocks (c, 20, power);
    s.grains.startSec = 2.0;
    c.setSettings (s);
    blocks (c, 1, power);
    c.reset();
    const int beforeReset = c.stats().restarts;
    c.noteOn (60, 0, 1.0f, 0);
    blocks (c, 20, power);
    s.grains.startSec = 3.0;
    c.setSettings (s);
    blocks (c, 20, power);
    const int afterReset = c.stats().restarts;

    // Global sync: a long note, one layer read 1 s later, Position moved: every playhead in the sample.
    gss::InstrumentSettings g = s;
    g.playheadMode = gss::PlayheadMode::globalSync;
    g.runFree = true;
    g.grains.startSec = 5.0;
    g.layers[1].offsetSec = -0.9;  // reads 0.9 s ahead: past the end at once
    gss::Instrument d;
    d.prepare (asset, layouts, nullptr);
    d.setOffline (true);
    d.setSettings (g);
    d.noteOn (60, 0, 1.0f, 0);
    blocks (d, static_cast<int> (0.5 * sr / block), power);
    g.grains.startSec = 5.5;
    d.setSettings (g);
    blocks (d, 20, power);
    double main = 0.0, at[16], spray[16];
    float gains[16];
    const int shown = d.displayPlayheads (main, at, spray, gains, 16);
    const double length = static_cast<double> (asset.numSamples) / sr;
    bool inside = shown == asset.numLayers && main >= 0.0 && main < length;
    for (int k = 0; k < shown; ++k)
        inside = inside && at[k] >= 0.0 && at[k] < length + 0.2;  // (0.2 s: the note ran on since the restart)
    const int syncRestarts = d.stats().restarts;

    // With helpers: the same render offline (a scrub at a crossfaded shape).
    gss::RealtimeWorkers workers;
    workers.start (2);
    gss::InstrumentSettings h = s;
    h.grains.shape = 0.5f;
    const auto scrubbed = [&] (gss::RealtimeWorkers* helpers) {
        gss::Instrument e;
        e.prepare (asset, layouts, helpers);
        e.setOffline (true);
        std::vector<float> out;
        gss::InstrumentSettings x = h;
        e.setSettings (x);
        e.noteOn (60, 0, 1.0f, 0);
        for (int b = 0; b < 200; ++b)
        {
            x.grains.startSec = 1.5 + 0.004 * b;
            e.setSettings (x);
            e.render (l.data(), r.data(), block);
            out.insert (out.end(), l.begin(), l.end());
        }
        return std::make_pair (out, e.stats().restarts);
    };
    const auto [alone, aloneRestarts] = scrubbed (nullptr);
    const auto [helped, helpedRestarts] = scrubbed (&workers);

    // The mode switched while a note sounds.
    gss::InstrumentSettings m = s;
    m.playheadMode = gss::PlayheadMode::retrigger;
    gss::Instrument f;
    f.prepare (asset, layouts, nullptr);
    f.setOffline (true);
    f.setSettings (m);
    f.noteOn (60, 0, 1.0f, 0);
    blocks (f, 40, power);
    m.playheadMode = gss::PlayheadMode::hold;
    f.setSettings (m);
    blocks (f, 2, power);
    double stopped = 0.0, later = 0.0;
    f.displayPlayheads (stopped, at, spray, gains, 16);
    blocks (f, 40, power);
    f.displayPlayheads (later, at, spray, gains, 16);
    m.playheadMode = gss::PlayheadMode::globalSync;
    f.setSettings (m);
    blocks (f, 40, power);
    const int switchRestarts = f.stats().restarts;

    std::printf ("  live edges: restarts after prepare() %d (pending before %d), released as due %d restart(s) %s, released before %d %s; "
                 "a new note as due %s / %s; after reset %d (before %d); global sync %d restart(s), playheads %s (main %.2f s); "
                 "with helpers %s (%d / %d restarts); switched to hold %.3f -> %.3f s, %d restarts\n",
                 afterPrepare, pendingBefore, offWithRestarts, offEnds ? "ends" : "HANGS", releaseRestarts, releaseEnds ? "ends" : "HANGS",
                 newNoteSounds ? "sounds" : "SILENT", newNoteEnds ? "ends" : "HANGS", afterReset - beforeReset, beforeReset, syncRestarts,
                 inside ? "in the sample" : "OUTSIDE", main, alone == helped ? "the same" : "DIFFERENT", aloneRestarts, helpedRestarts, stopped,
                 later, switchRestarts);
    CHECK (afterPrepare >= 1 && offWithRestarts == 1 && offEnds && releaseRestarts == 1 && releaseEnds);
    CHECK (newNoteSounds && newNoteEnds && afterReset - beforeReset >= 1);
    CHECK (syncRestarts == 1 && inside);
    CHECK (alone == helped && aloneRestarts > 5 && aloneRestarts == helpedRestarts);
    CHECK (stopped == later && switchRestarts == 0);
}

// What the attacks need when the layers' volumes change live: a single stream (every layer on
// the main playhead at 1) cannot take a layer's share (a layer's volume changed starts the note
// again), the groups can (no restart), a group skipped as muted cannot come back (restart);
// every layer's speed changed alike keeps the single stream (no restart).
void testLiveTransients()
{
    const int sr = 48000;
    std::vector<float> l, r;
    gatedTones (sr, 6.0, 2.0, l, r);
    const gss::SlotAsset asset = twoLayerAsset (l, r, sr, true);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    gss::InstrumentSettings base;
    base.grains.shape = 0.5f;
    base.grains.startSec = 1.0;
    const auto restarts = [&] (gss::InstrumentSettings s, auto change) { return playLive (asset, layouts, s, 0.6, 3.0, change).stats.restarts; };
    const int single = restarts (base, [] (double t, gss::InstrumentSettings& s) {
        if (t >= 0.3)
            s.layers[1].gain = 0.5f;
    });
    const int alike = restarts (base, [] (double t, gss::InstrumentSettings& s) {
        if (t >= 0.3)
            s.layers[0].speedScale = s.layers[1].speedScale = 0.5;
    });
    gss::InstrumentSettings grouped = base;
    grouped.layers[0].offsetSec = 0.2;
    const int groups = restarts (grouped, [] (double t, gss::InstrumentSettings& s) {
        if (t >= 0.3)
            s.layers[1].gain = 0.5f;
    });
    gss::InstrumentSettings muted = grouped;
    muted.layers[1].gain = 0.0f;
    const int back = restarts (muted, [] (double t, gss::InstrumentSettings& s) {
        if (t >= 0.3)
            s.layers[1].gain = 1.0f;
    });
    gss::InstrumentSettings synced = base;
    synced.playheadMode = gss::PlayheadMode::globalSync;
    synced.runFree = true;
    const int whole = restarts (synced, [] (double t, gss::InstrumentSettings& s) {
        if (t >= 0.3)
            s.layers[1].gain = 0.5f;
    });
    std::printf ("  attacks live: a layer's volume on the single stream %d restart(s), every speed alike %d, a volume in the groups %d, "
                 "a muted group back %d, a volume in the whole (unfiltered) group %d\n", single, alike, groups, back, whole);
    CHECK (single == 1 && alike == 0 && groups == 0 && back == 1 && whole == 1);
}

// Key detection (KeyDetect.h, prototype tests/test_morph.py): a plain scale's profile; a chord
// progression in A major (I IV V I), mono and stereo, confident; silence and nothing not; the
// confidence rule; the same profile with any thread count; cancelling; the alignment shifts.
void testKeyDetect()
{
    const auto same = [] (const gss::Key& a, const gss::Key& b) { return a.rootPc == b.rootPc && a.mode == b.mode; };
    const gss::Key aMajor { 9, gss::Mode::major };
    std::array<double, 12> profile {};
    const double weights[7] { 3.0, 1.0, 2.0, 1.0, 2.5, 1.0, 1.0 };
    for (std::size_t i = 0; i < 7; ++i)
        profile[static_cast<std::size_t> ((9 + aMajor.intervals()[i]) % 12)] = weights[i];
    CHECK (same (gss::guessKey (profile).key, aMajor));

    const int sr = 44100;
    const int chords[4][3] { { 57, 61, 64 }, { 50, 54, 57 }, { 52, 56, 59 }, { 57, 61, 64 } };
    std::vector<float> l (static_cast<std::size_t> (8 * sr)), r (l.size());
    for (std::size_t i = 0; i < l.size(); ++i)
    {
        const double t = static_cast<double> (i % static_cast<std::size_t> (2 * sr)) / sr;
        double x = 0.0;
        for (int m : chords[i / static_cast<std::size_t> (2 * sr)])
            x += 0.1 * std::sin (6.283185307179586 * 440.0 * std::exp2 ((m - 69) / 12.0) * t);
        l[i] = static_cast<float> (x);
        r[i] = static_cast<float> (0.7 * x);
    }
    const float* mono[1] { l.data() };
    const float* stereo[2] { l.data(), r.data() };
    const gss::KeyGuess monoGuess = gss::detectKey (mono, 1, static_cast<int> (l.size()), sr);
    const gss::KeyGuess stereoGuess = gss::detectKey (stereo, 2, static_cast<int> (l.size()), sr, 4);
    std::printf ("  key detection: I IV V I in A major -> root %d mode %d, r %.3f (runner-up root %d mode %d, %.3f), %s\n", monoGuess.key.rootPc,
                 static_cast<int> (monoGuess.key.mode), monoGuess.r, monoGuess.runnerUp.rootPc, static_cast<int> (monoGuess.runnerUp.mode),
                 monoGuess.runnerUpR, monoGuess.confident() ? "confident" : "NOT CONFIDENT");
    CHECK (same (monoGuess.key, aMajor) && monoGuess.confident() && same (stereoGuess.key, aMajor) && stereoGuess.confident());
    CHECK (! same (monoGuess.runnerUp, gss::Key { 6, gss::Mode::minor }));  // F# minor has A major's notes: not the runner-up
    // The prototype's profile of the same signal (measure.pitch_class_profile, float samples).
    const double prototype[12] { 0.0, 0.184562, 0.071416, 0.0, 0.227157, 0.0, 0.084608, 0.0, 0.090568, 0.256610, 0.0, 0.085079 };
    const auto monoProfile = gss::pitchClassProfile (mono, 1, static_cast<int> (l.size()), sr);
    double worst = 0.0;
    for (std::size_t i = 0; i < 12; ++i)
        worst = std::max (worst, std::abs (monoProfile[i] - prototype[i]));
    std::printf ("  key detection: the profile against the prototype's, largest difference %.2e\n", worst);
    CHECK (worst < 1e-3);
    // Half A major's template, half F# minor's (the same notes): the runner-up is a key with other notes.
    const double majorKk[12] { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
    const double minorKk[12] { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };
    std::array<double, 12> mixed {};
    for (int i = 0; i < 12; ++i)
        mixed[static_cast<std::size_t> (i)] = majorKk[(i - 9 + 12) % 12] + minorKk[(i - 6 + 12) % 12];
    const gss::KeyGuess both = gss::guessKey (mixed);
    const auto notes = [] (const gss::Key& k) {
        unsigned set = 0;
        for (int interval : k.intervals())
            set |= 1u << ((k.rootPc + interval) % 12);
        return set;
    };
    CHECK (notes (both.key) == notes (aMajor) && notes (both.runnerUp) != notes (aMajor));
    const auto one = gss::pitchClassProfile (stereo, 2, static_cast<int> (l.size()), sr, 1);
    const auto four = gss::pitchClassProfile (stereo, 2, static_cast<int> (l.size()), sr, 4);
    CHECK (one == four);
    std::vector<float> silence (static_cast<std::size_t> (2 * sr), 0.0f);
    const float* quiet[2] { silence.data(), silence.data() };
    CHECK (! gss::detectKey (quiet, 2, static_cast<int> (silence.size()), sr).confident());
    CHECK (! gss::detectKey (quiet, 2, 0, sr).confident() && ! gss::detectKey (nullptr, 2, 100, sr).confident());
    const gss::KeyGuess close { gss::Key { 0, gss::Mode::major }, 0.83, gss::Key { 4, gss::Mode::minor }, 0.80 };
    const gss::KeyGuess clear { gss::Key { 9, gss::Mode::major }, 0.89, gss::Key { 4, gss::Mode::major }, 0.80 };
    CHECK (! close.confident() && clear.confident());
    std::atomic<bool> stop { true };
    bool cancelled = false;
    try
    {
        gss::detectKey (stereo, 2, static_cast<int> (l.size()), sr, 2, &stop);
    }
    catch (const gss::AnalysisCancelled&)
    {
        cancelled = true;
    }
    CHECK (cancelled);
    using gss::AlignMode;
    CHECK (gss::alignShift ({ 5, gss::Mode::minor }, { 0, gss::Mode::major }, AlignMode::relative) == 4);  // F minor -> A minor -> C major
    CHECK (gss::alignShift ({ 0, gss::Mode::major }, aMajor, AlignMode::relative) == -3);
    CHECK (gss::alignShift ({ 0, gss::Mode::minor }, aMajor, AlignMode::relative) == -6);  // C minor (Eb major's notes)
    CHECK (gss::alignShift ({ 0, gss::Mode::major }, aMajor, AlignMode::tonic) == -3);
    CHECK (gss::alignShift ({ 0, gss::Mode::minor }, aMajor, AlignMode::tonic) == -3);
    CHECK (gss::alignShift ({ 0, gss::Mode::major }, aMajor, AlignMode::none) == 0);
    CHECK (gss::alignShift ({ 2, gss::Mode::dorian }, { 0, gss::Mode::major }, AlignMode::relative) == 0);  // D dorian: C major's notes
    CHECK (gss::alignShift ({ 11, gss::Mode::major }, { 0, gss::Mode::major }, AlignMode::tonic) == 1);
}

// The snap targets with the sample's key (AssetBuildOptions::alignSource): a C major triad into
// A major. Snapped as it is, C goes up to C# (equally near B and C#: the triad tone), E stays,
// G down to F#; aligned from C major (relative: -3 semitones, A major's notes) every note moves
// down three, C E G -> A C# E.
void testAlignedSnap()
{
    const int sr = 48000;
    std::vector<float> l (static_cast<std::size_t> (3 * sr));
    for (std::size_t i = 0; i < l.size(); ++i)
    {
        double x = 0.0;
        for (int m : { 60, 64, 67 })
            x += 0.1 * std::sin (6.283185307179586 * 440.0 * std::exp2 ((m - 69) / 12.0) * static_cast<double> (i) / sr);
        l[i] = static_cast<float> (x);
    }
    const float* in[2] { l.data(), l.data() };
    const gss::Key aMajor { 9, gss::Mode::major };
    // The correction of the region nearest each note's frequency, in the middle frame.
    const auto corrections = [&] (bool aligned) {
        gss::AssetBuildOptions options = engineOptions();
        options.alignSource = aligned;
        options.sourceKey = gss::Key { 0, gss::Mode::major };
        options.alignShift = gss::alignShift (options.sourceKey, aMajor, gss::AlignMode::relative);
        const gss::SlotAsset a = gss::buildSlotAsset (in, 2, static_cast<int> (l.size()), sr, aMajor, options);
        const int m = a.numFrames / 2;
        std::array<double, 3> out {};
        std::size_t note = 0;
        for (int midi : { 60, 64, 67 })
        {
            const double hz = 440.0 * std::exp2 ((midi - 69) / 12.0);
            double best = 1e9;
            for (std::uint32_t i = a.regionStart[static_cast<std::size_t> (m)]; i < a.regionStart[static_cast<std::size_t> (m) + 1]; ++i)
                if (a.regionPc[i] >= 0 && std::abs (a.regionHz[i] - hz) < best)
                {
                    best = std::abs (a.regionHz[i] - hz);
                    out[note] = gss::dsp::halfToFloat (a.regionCorrection[i]);
                }
            ++note;
        }
        return out;
    };
    const auto plain = corrections (false), aligned = corrections (true);
    std::printf ("  snap targets of C E G into A major: as they are %+.2f %+.2f %+.2f semitones, aligned from C major %+.2f %+.2f %+.2f\n",
                 plain[0], plain[1], plain[2], aligned[0], aligned[1], aligned[2]);
    CHECK (std::abs (plain[0] - 1.0) < 0.05 && std::abs (plain[1]) < 0.05 && std::abs (plain[2] + 1.0) < 0.05);
    for (double c : aligned)
        CHECK (std::abs (c + 3.0) < 0.05);
    std::vector<float> off (l.size());
    for (std::size_t i = 0; i < off.size(); ++i)
        off[i] = static_cast<float> (0.2 * std::sin (6.283185307179586 * 440.0 * std::exp2 ((62.6 - 69) / 12.0) * static_cast<double> (i) / sr));
    const float* offIn[2] { off.data(), off.data() };
    gss::AssetBuildOptions options = engineOptions();
    options.alignSource = true;
    options.sourceKey = gss::Key { 0, gss::Mode::minor };
    options.alignShift = gss::alignShift (options.sourceKey, aMajor, gss::AlignMode::tonic);
    const gss::SlotAsset minorAsset = gss::buildSlotAsset (offIn, 2, static_cast<int> (off.size()), sr, aMajor, options);
    const int m = minorAsset.numFrames / 2;
    double correction = 0.0, best = 1e9;
    const double hz = 440.0 * std::exp2 ((62.6 - 69) / 12.0);
    for (std::uint32_t i = minorAsset.regionStart[static_cast<std::size_t> (m)]; i < minorAsset.regionStart[static_cast<std::size_t> (m) + 1]; ++i)
        if (minorAsset.regionPc[i] >= 0 && std::abs (minorAsset.regionHz[i] - hz) < best)
        {
            best = std::abs (minorAsset.regionHz[i] - hz);
            correction = gss::dsp::halfToFloat (minorAsset.regionCorrection[i]);
        }
    std::printf ("  D + 60 cents from C minor (tonic, %+d) into A major: %+.2f semitones (C#: -1.60)\n", options.alignShift, correction);
    CHECK (options.alignShift == -3 && std::abs (correction + 1.6) < 0.05);
}

struct CollectParticles final : gss::ParticleSink
{
    std::vector<gss::Particle> got;
    void add (const gss::Particle& p) noexcept override
    {
        if (got.size() < got.capacity())
            got.push_back (p);
    }
};

// The particles the engines report (for display): a note at three shapes, with and without a
// sink, renders the same; the grains (time-only shape) read around the playhead (within the
// spray and a grain), each in a layer, in sub-bands at a banded shape; the tiles (tiles-only
// shape) in bands with their layer; the attacks of a single stream as every layer's (-1), with
// the layers apart as their group's first layer.
void testParticles()
{
    const int sr = 48000;
    std::vector<float> l, r;
    gatedTones (sr, 6.0, 2.0, l, r);
    const gss::SlotAsset asset = twoLayerAsset (l, r, sr, true);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    const auto render = [&] (float shape, gss::ParticleSink* sink, bool apart) {
        gss::InstrumentSettings s;
        s.grains.shape = shape;
        s.grains.startSec = 1.0;
        s.grains.spraySec = 0.1;
        if (apart)
            s.layers[1].offsetSec = 0.5;
        gss::Instrument instrument;
        instrument.prepare (asset, layouts, nullptr);
        instrument.setParticleSink (sink);
        instrument.setSettings (s);
        instrument.setOffline (true);
        return playPhrase (instrument, { { 60, 0, 0.0, 1.0 } }, sr, 1.2, 256);
    };
    bool same = true;
    for (float shape : { 0.0f, 0.3f, 0.5f, 1.0f })
    {
        CollectParticles sink;
        sink.got.reserve (100000);
        same = same && render (shape, nullptr, false) == render (shape, &sink, false);
    }
    CollectParticles grains, banded, tiles, attacks, groups;
    for (auto* c : { &grains, &banded, &tiles, &attacks, &groups })
        c->got.reserve (100000);
    render (0.0f, &grains, false);
    render (0.3f, &banded, false);
    render (1.0f, &tiles, false);
    render (0.0f, &attacks, false);
    render (0.0f, &groups, true);
    const double latency = 256.0 / sr;
    int grainCount = 0, near = 0, inLayer = 0, bandedCount = 0, withBand = 0, tileCount = 0, tileBands = 0, attackAll = 0, attackCount = 0;
    double longest = 0.0;
    for (const auto& p : grains.got)
        if (p.kind == gss::Particle::Kind::grain)
        {
            ++grainCount;
            longest = std::max (longest, static_cast<double> (p.lengthSec));
            inLayer += p.layer >= 0 && p.layer < asset.numLayers ? 1 : 0;
            // Its content centre within the spray of where the playhead was (the note's 1.2 s, read at speed 1 from 1 s).
            const double centre = p.sourceSec + p.spanSec / 2.0;
            near += centre > 1.0 - 0.1 - 0.05 && centre < 1.0 + 1.2 - latency + 0.1 + 0.05 ? 1 : 0;
        }
    for (const auto& p : banded.got)
        if (p.kind == gss::Particle::Kind::grain)
        {
            ++bandedCount;
            withBand += p.hiHz > p.loHz && p.loHz >= 0.0f && p.hiHz <= sr / 2.0f + 2.0f * sr / asset.fftSize ? 1 : 0;  // (the top band ends a bin past Nyquist)
        }
    for (const auto& p : tiles.got)
        if (p.kind == gss::Particle::Kind::tile)
        {
            ++tileCount;
            tileBands += p.hiHz > p.loHz && p.layer >= 0 && p.layer < asset.numLayers ? 1 : 0;
        }
    for (const auto& p : attacks.got)
        if (p.kind == gss::Particle::Kind::attack)
        {
            ++attackCount;
            attackAll += p.layer == -1 ? 1 : 0;
        }
    bool groupLayers = true;
    int groupCount = 0;
    for (const auto& p : groups.got)
        if (p.kind == gss::Particle::Kind::attack)
        {
            ++groupCount;
            groupLayers = groupLayers && (p.layer == 0 || p.layer == 1);
        }
    std::printf ("  particles: renders the same with a sink %s; %d grains (%d in a layer, %d near the playhead, longest %.0f ms), "
                 "%d banded (%d with a band), %d tiles (%d in a band), %d attack grains (%d every layer's), %d with the layers apart\n",
                 same ? "yes" : "NO", grainCount, inLayer, near, 1000.0 * longest, bandedCount, withBand, tileCount, tileBands, attackCount,
                 attackAll, groupCount);
    int perLayer[2] {};
    for (const auto& p : grains.got)
        if (p.kind == gss::Particle::Kind::grain && p.layer >= 0 && p.layer < 2)
            ++perLayer[p.layer];
    CHECK (same && grainCount > 20 && inLayer == grainCount && near == grainCount && perLayer[0] > 5 && perLayer[1] > 5);
    CHECK (bandedCount > grainCount && withBand == bandedCount && tileCount > 20 && tileBands == tileCount);
    CHECK (attackCount > 5 && attackAll == attackCount && groupCount > 5 && groupLayers);
}

struct MemorySink final : gss::ByteSink
{
    std::vector<unsigned char> bytes;
    bool write (const void* data, std::size_t n) override
    {
        const auto* p = static_cast<const unsigned char*> (data);
        bytes.insert (bytes.end(), p, p + n);
        return true;
    }
};

struct MemorySource final : gss::ByteSource
{
    const std::vector<unsigned char>& bytes;
    std::size_t at = 0;
    explicit MemorySource (const std::vector<unsigned char>& b) : bytes (b) {}
    bool read (void* data, std::size_t n) override
    {
        if (n > bytes.size() - at)
            return false;
        std::memcpy (data, bytes.data() + at, n);
        at += n;
        return true;
    }
};

// The asset on disk (S3-3, the analysis cache): written and read back it is the same asset
// (written again, byte for byte; the same render); a file cut short, of another version, with a
// size or a value changed, or of nothing at all is refused (the asset left empty). The hash
// is the same for the same bytes and differs for others.
void testAssetFile()
{
    const int sr = 48000;
    std::vector<float> l, r;
    gatedTones (sr, 3.0, 1.0, l, r);
    const gss::SlotAsset asset = twoLayerAsset (l, r, sr, true);
    MemorySink sink;
    CHECK (gss::writeSlotAsset (asset, sink));
    gss::SlotAsset back;
    std::string error;
    MemorySource source (sink.bytes);
    const bool read = gss::readSlotAsset (source, back, error);
    MemorySink again;
    gss::writeSlotAsset (back, again);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    const auto play = [&] (const gss::SlotAsset& a) {
        gss::InstrumentSettings s;
        s.grains.shape = 0.5f;
        s.grains.startSec = 0.5;
        gss::Instrument instrument;
        instrument.prepare (a, layouts, nullptr);
        instrument.setSettings (s);
        instrument.setOffline (true);
        return playPhrase (instrument, { { 60, 0, 0.0, 0.8 } }, sr, 1.0, 256);
    };
    std::printf ("  asset file: %.1f MB, read back %s, written again %s, renders %s\n", sink.bytes.size() / 1e6, read ? "yes" : error.c_str(),
                 again.bytes == sink.bytes ? "the same" : "DIFFERENT", play (asset) == play (back) ? "the same" : "DIFFERENT");
    CHECK (read && again.bytes == sink.bytes && play (asset) == play (back));
    const auto refused = [&] (std::vector<unsigned char> bytes) {
        gss::SlotAsset x;
        std::string why;
        MemorySource s (bytes);
        const bool ok = gss::readSlotAsset (s, x, why);
        return ! ok && x.numFrames == 0 && ! why.empty();
    };
    auto cut = sink.bytes;
    cut.resize (cut.size() / 2);
    auto version = sink.bytes;
    version[4] ^= 1;
    auto frames = sink.bytes;
    frames[8 + 3 * 4] ^= 1;  // numFrames
    auto value = sink.bytes;
    value[value.size() - 3] = 0xff;  // the rest spectrum's last value: not a number
    value[value.size() - 2] = 0xff;
    value[value.size() - 1] = 0xff;
    CHECK (refused (cut) && refused (version) && refused (frames) && refused (value) && refused ({}) && refused ({ 'G', 'S', 'S', 'A' }));
    const char text[] = "granular spectral synth";
    CHECK (gss::hashBytes (text, sizeof text) == gss::hashBytes (text, sizeof text) && gss::hashBytes (text, sizeof text) != gss::hashBytes (text, sizeof text - 1)
           && gss::hashBytes (text, sizeof text, 1) != gss::hashBytes (text, sizeof text, 2));
}

// Steady tones a second each (or `step` seconds), a frequency per step: where the playhead reads
// tells the pitch.
gss::SlotAsset toneStepsAsset (int sr, int steps, double step, double firstHz, double ratio, float level)
{
    std::vector<float> l (static_cast<std::size_t> (steps * step * sr));
    double phase = 0.0;
    for (std::size_t i = 0; i < l.size(); ++i)
    {
        const int k = static_cast<int> (static_cast<double> (i) / (step * sr));
        phase += 6.283185307179586 * firstHz * std::pow (ratio, k) / sr;
        l[i] = static_cast<float> (level * std::sin (phase));
    }
    return stereoAsset (l, l, sr);
}

double tonePower (const std::vector<float>& x, int sr, double hz, double from, double to)
{
    double re = 0.0, im = 0.0;
    const auto a = static_cast<std::size_t> (from * sr), b = std::min (x.size(), static_cast<std::size_t> (to * sr));
    for (std::size_t i = a; i < b; ++i)
    {
        const double w = 6.283185307179586 * hz * static_cast<double> (i) / sr;
        re += x[i] * std::cos (w);
        im -= x[i] * std::sin (w);
    }
    const double n = static_cast<double> (std::max<std::size_t> (1, b - a));
    return (re * re + im * im) / (n * n);
}

// A / B (S3-4): B loaded but not mixed in is A alone, bit for bit; all from B: B's tone where
// B's playhead is by percentage (B twice as long: at A's 5 s, B's 10 s, its third step),
// none of A's, at A's loudness (B 12 dB quieter, matched; unmatched: 12 dB down); half and
// half: each tone at about half the power; the mix turned up while a note plays: B started
// on a new voice (once), then more of it with no restart; B's particles marked as B's.
// The power within +-8 % of hz in x over [from, to) seconds (Hann, one FFT): the whole lobe of a
// tone played by grains of random phase (its exact frequency alone would be a random slice).
double bandPower (const std::vector<float>& x, int sr, double hz, double from, double to)
{
    const auto a = static_cast<std::size_t> (from * sr), b = std::min (x.size(), static_cast<std::size_t> (to * sr));
    int n = 1;
    while (static_cast<std::size_t> (n) < b - a)
        n *= 2;
    gss::dsp::RealFft fft (n);
    std::vector<float> frame (static_cast<std::size_t> (n), 0.0f);
    for (std::size_t i = a; i < b; ++i)
        frame[i - a] = x[i] * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * static_cast<double> (i - a) / static_cast<double> (b - a)));
    std::vector<std::complex<float>> spec (static_cast<std::size_t> (fft.numBins()));
    fft.forward (frame.data(), spec.data());
    double sum = 0.0;
    for (int k = static_cast<int> (std::ceil (hz * 0.92 * n / sr)); k <= static_cast<int> (hz * 1.08 * n / sr); ++k)
        sum += std::norm (spec[static_cast<std::size_t> (k)]);
    return sum / (static_cast<double> (n) * static_cast<double> (b - a));  // (Parseval: any window length compares)
}

// Many steady partials of random frequency and phase between lo and hi Hz (a broadband sound:
// its power in that range is steady, played by grains or tiles alike).
std::vector<float> clusterSignal (int sr, double seconds, double lo, double hi, float level, unsigned seed);

gss::SlotAsset clusterAsset (int sr, double seconds, double lo, double hi, float level, unsigned seed)
{
    const auto l = clusterSignal (sr, seconds, lo, hi, level, seed);
    return stereoAsset (l, l, sr);
}

std::vector<float> clusterSignal (int sr, double seconds, double lo, double hi, float level, unsigned seed)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<double> f (lo, hi), ph (0.0, 6.283185307179586);
    std::vector<double> hz (120), phase (120);
    for (std::size_t k = 0; k < hz.size(); ++k)
    {
        hz[k] = f (rng);
        phase[k] = ph (rng);
    }
    std::vector<float> l (static_cast<std::size_t> (seconds * sr));
    for (std::size_t i = 0; i < l.size(); ++i)
    {
        double x = 0.0;
        for (std::size_t k = 0; k < hz.size(); ++k)
            x += std::sin (phase[k] + 6.283185307179586 * hz[k] * static_cast<double> (i) / sr);
        l[i] = static_cast<float> (level * x / std::sqrt (static_cast<double> (hz.size())));
    }
    return l;
}

// The power within [lo, hi] Hz of x over [from, to) seconds (Hann, one FFT).
double rangePower (const std::vector<float>& x, int sr, double lo, double hi, double from, double to)
{
    const auto a = static_cast<std::size_t> (from * sr), b = std::min (x.size(), static_cast<std::size_t> (to * sr));
    int n = 1;
    while (static_cast<std::size_t> (n) < b - a)
        n *= 2;
    gss::dsp::RealFft fft (n);
    std::vector<float> frame (static_cast<std::size_t> (n), 0.0f);
    for (std::size_t i = a; i < b; ++i)
        frame[i - a] = x[i] * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * static_cast<double> (i - a) / static_cast<double> (b - a)));
    std::vector<std::complex<float>> spec (static_cast<std::size_t> (fft.numBins()));
    fft.forward (frame.data(), spec.data());
    double sum = 0.0;
    for (int k = static_cast<int> (std::ceil (lo * n / sr)); k <= static_cast<int> (hi * n / sr); ++k)
        sum += std::norm (spec[static_cast<std::size_t> (k)]);
    return sum / (static_cast<double> (n) * static_cast<double> (b - a));
}

void testAB()
{
    const int sr = 48000;
    const gss::SlotAsset a = toneStepsAsset (sr, 6, 2.0, 300.0, 1.2, 0.3f);
    const gss::SlotAsset b = toneStepsAsset (sr, 6, 4.0, 700.0, 1.15, 0.075f);  // twice as long, 12 dB quieter
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, a.fftSize, gss::timeBandSemitones (0.6f));
    const double aHz = 300.0 * 1.2 * 1.2, bHz = 700.0 * 1.15 * 1.15;  // both their third steps
    struct Run
    {
        std::vector<float> left;
        int restarts = 0;
        int bParticles = 0, aParticles = 0;
    };
    const auto play = [&] (bool withB, float mix, bool match, float shape, double seconds, auto change) {
        gss::InstrumentSettings s;
        s.grains.shape = shape;
        s.grains.startSec = 5.0;  // the middle of A's third step; B's at 10 s, of its third
        s.grains.spraySec = 0.02;
        s.playheadMode = gss::PlayheadMode::hold;
        s.snapStrength = 0.0f;
        s.mixB = mix;
        s.matchLevels = match;
        gss::Instrument instrument;
        if (withB)
            instrument.prepare (a, &b, layouts, nullptr);
        else
            instrument.prepare (a, layouts, nullptr);
        CollectParticles sink;
        sink.got.reserve (400000);
        instrument.setParticleSink (&sink);
        instrument.setOffline (true);
        Run run;
        const int block = 256, total = static_cast<int> (seconds * sr);
        std::vector<float> l (static_cast<std::size_t> (block)), r (l.size());
        for (int at = 0; at < total; at += block)
        {
            change (static_cast<double> (at) / sr, s);
            instrument.setSettings (s);
            if (at == 0)
                instrument.noteOn (60, 0, 1.0f, 0);
            instrument.render (l.data(), r.data(), block);
            run.left.insert (run.left.end(), l.begin(), l.end());
        }
        run.restarts = instrument.stats().restarts;
        for (const auto& p : sink.got)
            (p.slot == 1 ? run.bParticles : run.aParticles) += 1;
        return run;
    };
    const auto none = [] (double, gss::InstrumentSettings&) {};
    const auto db = [] (double p) { return 10.0 * std::log10 (p + 1e-30); };
    bool identical = true;
    for (float shape : { 0.3f, 0.5f, 1.0f })
        identical = identical && play (true, 0.0f, true, shape, 1.5, none).left == play (false, 0.0f, true, shape, 1.5, none).left;
    // All from B (no draws: exact), at the tiles' shape.
    const Run onlyA = play (true, 0.0f, true, 1.0f, 1.5, none), onlyB = play (true, 1.0f, true, 1.0f, 1.5, none);
    const Run unmatched = play (true, 1.0f, false, 1.0f, 1.5, none), halfTiles = play (true, 0.5f, true, 1.0f, 1.5, none);
    const double aOfA = db (tonePower (onlyA.left, sr, aHz, 0.5, 1.5)), bOfB = db (tonePower (onlyB.left, sr, bHz, 0.5, 1.5));
    const double aOfB = db (tonePower (onlyB.left, sr, aHz, 0.5, 1.5)), bOfUnmatched = db (tonePower (unmatched.left, sr, bHz, 0.5, 1.5));
    // Shares, on broadband sounds (a held tone's power swings with its grains' phases: a share
    // measured on it is noise): A low partials, B high ones, B twice as long.
    const gss::SlotAsset lowA = clusterAsset (sr, 8.0, 200.0, 1000.0, 0.3f, 3), highB = clusterAsset (sr, 16.0, 2000.0, 6000.0, 0.3f, 4);
    const auto share = [&] (float mix, float shape, auto change) {
        gss::InstrumentSettings s;
        s.grains.shape = shape;
        s.grains.startSec = 3.0;
        s.grains.spraySec = 0.1;
        s.grains.overlap = 16.0f;  // (many grains: a share of a few is mostly the luck of the draw)
        s.snapStrength = 0.0f;
        s.mixB = mix;
        gss::Instrument instrument;
        instrument.prepare (lowA, &highB, layouts, nullptr);
        instrument.setOffline (true);
        std::vector<float> out;
        const int block = 256, total = static_cast<int> (3.0 * sr);
        std::vector<float> l (static_cast<std::size_t> (block)), r (l.size());
        int restarts = 0;
        for (int at = 0; at < total; at += block)
        {
            change (static_cast<double> (at) / sr, s);
            instrument.setSettings (s);
            if (at == 0)
                instrument.noteOn (60, 0, 1.0f, 0);
            instrument.render (l.data(), r.data(), block);
            out.insert (out.end(), l.begin(), l.end());
        }
        restarts = instrument.stats().restarts;
        return std::make_pair (out, restarts);
    };
    const auto lowDb = [&] (const std::vector<float>& x, double from, double to) { return db (rangePower (x, sr, 150.0, 1100.0, from, to)); };
    const auto highDb = [&] (const std::vector<float>& x, double from, double to) { return db (rangePower (x, sr, 1800.0, 6500.0, from, to)); };
    double worstShare = 0.0;
    for (float shape : { 0.3f, 1.0f })
    {
        const auto allA = share (0.0f, shape, none).first, allB = share (1.0f, shape, none).first;
        for (float mix : { 0.25f, 0.5f, 0.75f })
        {
            const auto mixed = share (mix, shape, none).first;
            const double aErr = lowDb (mixed, 0.8, 3.0) - (lowDb (allA, 0.8, 3.0) + 10.0 * std::log10 (1.0 - mix));
            const double bErr = highDb (mixed, 0.8, 3.0) - (highDb (allB, 0.8, 3.0) + 10.0 * std::log10 (mix));
            std::printf ("  A/B shares at shape %.1f, %.0f %% B: A %+.1f dB, B %+.1f dB from their shares of the power\n", shape, 100.0 * mix, aErr, bErr);
            worstShare = std::max ({ worstShare, std::abs (aErr), std::abs (bErr) });
        }
    }
    std::printf ("  A/B: B loaded, mix 0: %s A alone; all B (tiles): B's third step %.1f dB (A's tone alone %.1f dB; A's tone in it %.1f dB); "
                 "unmatched %.1f dB; particles at half A %d / B %d (all B: %d / %d)\n",
                 identical ? "the same as" : "DIFFERENT FROM", bOfB, aOfA, aOfB, bOfUnmatched, halfTiles.aParticles,
                 halfTiles.bParticles, onlyB.aParticles, onlyB.bParticles);
    CHECK (identical);
    CHECK (std::abs (bOfB - aOfA) < 1.5 && aOfB < bOfB - 30.0 && std::abs (bOfUnmatched - (bOfB - 12.0)) < 1.5);
    CHECK (worstShare < 1.0);
    CHECK (halfTiles.aParticles > 50 && halfTiles.bParticles > 50 && onlyB.aParticles == 0 && onlyB.bParticles > 50 && onlyA.bParticles == 0);
    // Live (grains): B mixed in at 0.4 s (a restart: B was not started), then more of it at 1.5 s (no restart).
    const auto [live, liveRestarts] = share (0.0f, 0.3f, [] (double t, gss::InstrumentSettings& s) {
        s.mixB = t >= 1.5 ? 0.9f : t >= 0.4 ? 0.3f : 0.0f;
    });
    const auto allB = share (1.0f, 0.3f, none).first;
    // (each window against all B over the same one: the cluster's power wanders a little)
    const double expEarly = highDb (allB, 0.6, 1.45) + 10.0 * std::log10 (0.3), expLate = highDb (allB, 1.7, 3.0) + 10.0 * std::log10 (0.9);
    const double bBefore = highDb (live, 0.05, 0.35), bEarly = highDb (live, 0.6, 1.45), bLate = highDb (live, 1.7, 3.0);
    std::printf ("  A/B live: %d restart(s); B %.1f dB before, %.1f at 30 %% (expected %.1f), %.1f at 90 %% (%.1f)\n", liveRestarts, bBefore,
                 bEarly, expEarly, bLate, expLate);
    CHECK (liveRestarts == 1 && bEarly > bBefore + 20.0 && std::abs (bEarly - expEarly) < 1.0 && std::abs (bLate - expLate) < 1.0);
}
// The curves (S3-5, prototype proto/gss/curves.py): tilt and bend, breakpoints, clipping, the
// frequency axis; a band's playhead from them (offset heard later reads earlier, speed, freeze,
// spray within its limit, volume, the A/B push); the time bands' places along them; past eight
// layers, the layers' playheads from the curves along the layers.
void testCurves()
{
    gss::Curve c;
    CHECK (c.flat() && c.at (0.3f) == 0.0f);
    c.tilt = 1.0f;
    CHECK (! c.flat() && std::abs (c.at (0.0f) + 1.0f) < 1e-6f && std::abs (c.at (0.75f) - 0.5f) < 1e-6f && c.at (2.0f) == 1.0f);
    c.tilt = 0.5f;
    c.bend = 0.5f;  // u = x^(2^-1)
    CHECK (std::abs (c.at (0.25f) - 0.5f * (2.0f * 0.5f - 1.0f)) < 1e-6f && std::abs (c.at (0.64f) - 0.5f * (2.0f * 0.8f - 1.0f)) < 1e-6f);
    c.tilt = 3.0f;  // clipped to 1
    c.bend = 0.0f;
    CHECK (std::abs (c.at (1.0f) - 1.0f) < 1e-6f);
    gss::Curve p;
    p.numPoints = 2;
    p.x = { 0.2f, 0.8f };
    p.y = { -0.5f, 1.0f };
    CHECK (std::abs (p.at (0.1f) + 0.5f) < 1e-6f && std::abs (p.at (0.5f) - 0.25f) < 1e-6f && std::abs (p.at (0.9f) - 1.0f) < 1e-6f);
    p.y = { 0.0f, 0.0f };
    CHECK (p.flat());
    CHECK (gss::frequencyToCurveX (40.0) == 0.0f && gss::frequencyToCurveX (16000.0) == 1.0f && std::abs (gss::frequencyToCurveX (800.0) - 0.5f) < 1e-6f
           && gss::frequencyToCurveX (20.0) == 0.0f && gss::frequencyToCurveX (-1.0) == 0.0f);

    gss::PlayheadCurves curves;
    CHECK (curves.flat());
    curves.offset.tilt = 1.0f;     // at x 1: +1, heard 2 s later
    curves.speed.numPoints = 1;    // +0.5 everywhere: x2
    curves.speed.y[0] = 0.5f;
    curves.spray.numPoints = 1;    // +1: x4, held to the largest spray
    curves.spray.y[0] = 1.0f;
    curves.volume.numPoints = 1;   // -0.5: -6 dB
    curves.volume.y[0] = -0.5f;
    curves.mixB.numPoints = 1;
    curves.mixB.y[0] = 0.5f;
    CHECK (! curves.flat());
    gss::BandCurves band;
    band.curves = &curves;
    band.keep = 0.3f;
    band.mixSign = 1.0f;
    band.speed = 1.0;
    band.spraySec = 0.2;  // x4 would be 0.8 s: held to 0.4
    const gss::GrainProgram top = band.at (1.0f);
    CHECK (std::abs (top.offsetSec + 2.0) < 1e-9 && std::abs (top.speedScale - 2.0) < 1e-9 && std::abs (top.sprayScale - 2.0) < 1e-9
           && std::abs (top.gain - std::pow (10.0f, -6.0f / 20.0f)) < 1e-5f && std::abs (top.keep - 0.8f) < 1e-6f);
    band.mixSign = -1.0f;  // A's way: 0.3 - 0.5, clamped
    band.speed = 3.0;      // x2 would pass 4x: held there
    const gss::GrainProgram held = band.at (0.0f);
    CHECK (held.keep == 0.0f && std::abs (held.speedScale - 4.0 / 3.0) < 1e-9 && std::abs (held.offsetSec - 2.0) < 1e-9);  // x 0: -1, heard earlier
    curves.freeze.numPoints = 1;
    curves.freeze.y[0] = 0.1f;
    CHECK (band.at (0.5f).speedScale == 0.0);
    CHECK (std::abs (gss::largestMixB (curves, 0.2f) - 0.7f) < 1e-6f && gss::largestMixB (gss::PlayheadCurves {}, 0.0f) == 0.0f);

    // The time bands' places along the curves rise with them; the full band sits at 0.5.
    gss::TimeBandLayout layout;
    layout.build (48000, 8192, 12.0f);
    bool rising = true;
    for (std::size_t b = 1; b < layout.bands.size(); ++b)
        rising = rising && layout.bands[b].curveX >= layout.bands[b - 1].curveX;
    gss::TimeBandLayout full;
    full.build (48000, 8192, 120.0f);
    std::printf ("  curves: %zu bands of 12 semitones from x %.2f to %.2f; the full band at %.2f\n", layout.bands.size(),
                 layout.bands.front().curveX, layout.bands.back().curveX, full.bands[0].curveX);
    CHECK (rising && layout.bands.front().curveX < 0.1f && layout.bands.back().curveX > 0.9f && full.bands[0].curveX == 0.5f);

    // Ten layers: theirs from the curves along the layers (the playhead controls of the first eight
    // unused).
    gss::InstrumentSettings s;
    s.curves.volume.tilt = 1.0f;
    s.curves.offset.numPoints = 1;
    s.curves.offset.y[0] = 0.25f;  // all heard 0.5 s later
    s.layers[0].offsetSec = 1.0;   // (not used)
    s.layers[0].speedScale = 2.0;  // (not used)
    std::array<gss::GrainProgram, gss::InstrumentSettings::maxLayers> programs {};
    CHECK (gss::Instrument::layerPrograms (s, 10, 0.0, 20.0, programs));
    // (2026-11-10) A layer's own gain still counts over the curve's: its mute or another's solo
    // silences it, whichever of the sixteen it is; the others as the curves have them.
    {
        gss::InstrumentSettings silenced = s;
        silenced.layers[2].gain = 0.0f;
        silenced.layers[9].gain = 0.0f;
        std::array<gss::GrainProgram, gss::InstrumentSettings::maxLayers> with {};
        CHECK (gss::Instrument::layerPrograms (silenced, 10, 0.0, 20.0, with));
        bool othersKept = true;
        for (std::size_t k = 0; k < 10; ++k)
            if (k != 2 && k != 9)
                othersKept = othersKept && with[k].gain == programs[k].gain && with[k].offsetSec == programs[k].offsetSec;
        CHECK (with[2].gain == 0.0f && with[9].gain == 0.0f && othersKept);
    }
    bool alongLayers = true;
    for (int k = 0; k < 10; ++k)
    {
        const double expected = std::pow (10.0, 12.0 * (2.0 * k / 9.0 - 1.0) / 20.0);
        alongLayers = alongLayers && std::abs (programs[static_cast<std::size_t> (k)].gain - expected) < 1e-4 * expected
                   && std::abs (programs[static_cast<std::size_t> (k)].offsetSec + 0.5) < 1e-9;
    }
    CHECK (alongLayers);
    s.layerMode = gss::LayerMode::classic;  // Classic: none of the layers' own
    CHECK (! gss::Instrument::layerPrograms (s, 10, 0.0, 20.0, programs) && programs[3].gain == 1.0f);
}

// A tone of hz gated on over [from, to) of `seconds`, both channels.
std::vector<float> gatedSine (int sr, double seconds, double hz, float level, double from, double to)
{
    std::vector<float> x (static_cast<std::size_t> (seconds * sr), 0.0f);
    for (std::size_t i = 0; i < x.size(); ++i)
    {
        const double t = static_cast<double> (i) / sr;
        const double edge = std::clamp (std::min (t - from, to - t) / 0.01, 0.0, 1.0);
        x[i] = static_cast<float> (level * edge * std::sin (6.283185307179586 * hz * t));
    }
    return x;
}

// One note (Classic or Modern) of these settings; the left channel.
std::vector<float> playOne (const gss::SlotAsset& a, const gss::SlotAsset* b, const gss::TimeBandLayoutTable& layouts,
                            const gss::InstrumentSettings& settings, double seconds, bool classic, int* restarts = nullptr,
                            const std::function<void (double, gss::InstrumentSettings&)>& change = {})
{
    const int sr = a.sampleRate;
    gss::Instrument instrument;
    instrument.prepare (a, b, layouts, nullptr, 256, 0, classic);
    gss::InstrumentSettings s = settings;
    instrument.setSettings (s);
    instrument.setOffline (true);
    const int block = 256, total = static_cast<int> (seconds * sr);
    std::vector<float> l (static_cast<std::size_t> (total)), r (l.size());
    for (int at = 0; at < total; at += block)
    {
        const int n = std::min (block, total - at);
        if (change)
        {
            change (static_cast<double> (at) / sr, s);
            instrument.setSettings (s);
        }
        if (at == 0)
            instrument.noteOn (60, 0, 1.0f, 0);
        instrument.render (l.data() + at, r.data() + at, n);
    }
    if (restarts != nullptr)
        *restarts = instrument.stats().restarts;
    return l;
}

// The power-weighted mean time (s) of hz in x.
double toneCentroid (const std::vector<float>& x, int sr, double hz)
{
    const auto e = toneEnvelope (x, 0, x.size(), sr, hz);
    double sum = 0.0, weighted = 0.0;
    for (std::size_t i = 0; i < e.size(); ++i)
    {
        sum += e[i];
        weighted += e[i] * (static_cast<double> (i) * 0.01 + 0.02);
    }
    return sum > 0.0 ? weighted / sum : 0.0;
}

// The time engine's bands at a shape: the power-weighted mean of f (band) over the bands a tone of
// hz lies in (their crossfade shares of its power).
double overToneBands (const gss::TimeBandLayout& layout, int sr, int fftSize, double hz, const std::function<double (const gss::TimeBand&)>& f)
{
    const int bin = static_cast<int> (std::lround (hz * fftSize / sr));
    double sum = 0.0, weight = 0.0;
    for (const gss::TimeBand& band : layout.bands)
        if (bin >= band.lo && bin < band.hi)
        {
            const double w = layout.weights.empty() ? 1.0 : layout.weights[band.weightOffset + static_cast<std::size_t> (bin - band.lo)];  // (the full band: none)
            sum += w * w * f (band);
            weight += w * w;
        }
    return weight > 0.0 ? sum / weight : f (layout.bands.front());
}

// For display (S3-8): Classic's playhead along frequency, as the engines read. With an offset
// curve the bands' positions differ by the curve's offsets at their places (tiles at shape 1,
// the time-domain bands at 0.3); shape 0 is one band, on the main playhead; a live speed change
// goes on from where they read (no jump); Modern has none. The layers' state: a frozen layer's
// playhead stands still, the others don't; the level follows the release.
void testDisplayBands()
{
    const int sr = 48000;
    const auto tone = mix (gatedSine (sr, 9.0, 200.0, 0.3f, 0.0, 9.0), gatedSine (sr, 9.0, 3000.0, 0.15f, 0.0, 9.0));
    const gss::SlotAsset asset = stereoAsset (tone, tone, sr);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    const auto settings = [] (float shape, bool classic) {
        gss::InstrumentSettings s;
        s.layerMode = classic ? gss::LayerMode::classic : gss::LayerMode::modern;
        s.grains.shape = shape;
        s.grains.startSec = 4.0;
        s.grains.spraySec = 0.02;
        s.snapStrength = 0.0f;
        s.releaseSec = 0.2;
        s.curves.offset.tilt = 0.5f;
        return s;
    };
    constexpr int block = 256, most = 48;
    std::vector<float> l (block), r (block);
    struct Bands
    {
        int n = 0;
        float x[most] {};
        double at[most] {}, spray[most] {};
    };
    const auto bandsOf = [&] (gss::Instrument& instrument) {
        Bands b;
        b.n = instrument.displayBands (b.x, b.at, b.spray, most);
        return b;
    };
    const auto play = [&] (gss::Instrument& instrument, double seconds) {
        for (int i = 0; i < static_cast<int> (seconds * sr / block); ++i)
            instrument.render (l.data(), r.data(), block);
    };
    // Offsets along the curve: each band's position less the curve's offset there is the same.
    bool offsetsRight = true;
    for (float shape : { 0.3f, 1.0f })
    {
        gss::Instrument instrument;
        instrument.prepare (asset, nullptr, layouts, nullptr, block, 0, true);
        const auto s = settings (shape, true);
        instrument.setSettings (s);
        instrument.setOffline (true);
        instrument.noteOn (60, 0, 1.0f, 0);
        play (instrument, 1.0);
        const Bands b = bandsOf (instrument);
        gss::BandCurves curves;
        curves.curves = &s.curves;
        double lowest = 1e9, highest = -1e9;
        for (int i = 0; i < b.n; ++i)
        {
            const double base = b.at[i] - curves.at (b.x[i]).offsetSec;
            lowest = std::min (lowest, base);
            highest = std::max (highest, base);
        }
        std::printf ("  display bands at shape %.1f: %d, x %.2f .. %.2f, at %.2f .. %.2f s, less the curve's offsets within %.3f s\n", shape, b.n,
                     b.n > 0 ? b.x[0] : 0.0f, b.n > 0 ? b.x[b.n - 1] : 0.0f, b.n > 0 ? b.at[0] : 0.0, b.n > 0 ? b.at[b.n - 1] : 0.0,
                     highest - lowest);
        offsetsRight = offsetsRight && b.n >= 2 && highest - lowest < 0.02 && b.at[0] > b.at[b.n - 1] + 0.5;  // highs heard later: read earlier
    }
    // Shape 0: one band, the full one.
    int fullBands = -1;
    float fullX = -1.0f;
    {
        gss::Instrument instrument;
        instrument.prepare (asset, nullptr, layouts, nullptr, block, 0, true);
        instrument.setSettings (settings (0.0f, true));
        instrument.setOffline (true);
        instrument.noteOn (60, 0, 1.0f, 0);
        play (instrument, 0.5);
        const Bands b = bandsOf (instrument);
        fullBands = b.n;
        fullX = b.n > 0 ? b.x[0] : -1.0f;
    }
    // A live speed change at shape 1: no jump, then the new speed.
    double jump = 1e9, advance = 0.0;
    {
        gss::Instrument instrument;
        instrument.prepare (asset, nullptr, layouts, nullptr, block, 0, true);
        auto s = settings (1.0f, true);
        instrument.setSettings (s);
        instrument.setOffline (true);
        instrument.noteOn (60, 0, 1.0f, 0);
        play (instrument, 0.5);
        const Bands before = bandsOf (instrument);
        s.grains.speed = 0.25;
        instrument.setSettings (s);
        play (instrument, 0.1);
        const Bands just = bandsOf (instrument);
        play (instrument, 1.0);
        const Bands later = bandsOf (instrument);
        if (before.n > 0 && just.n == before.n && later.n == before.n)
        {
            jump = std::abs (just.at[0] - before.at[0]);
            advance = later.at[0] - just.at[0];
        }
    }
    // Modern: no bands; a frozen layer stands still; the level falls in the release.
    int modernBands = -1;
    bool frozenRight = false, levelRight = false;
    {
        gss::Instrument instrument;
        instrument.prepare (asset, nullptr, layouts, nullptr, block, 0, false);
        auto s = settings (0.3f, false);
        s.layers[1].frozen = true;
        instrument.setSettings (s);
        instrument.setOffline (true);
        instrument.noteOn (60, 0, 1.0f, 0);
        play (instrument, 0.5);
        modernBands = bandsOf (instrument).n;
        float level = 0.0f;
        bool frozen[16] {};
        const int layers = instrument.displayState (level, frozen, 16);
        frozenRight = layers >= 2 && ! frozen[0] && frozen[1];
        const float sounding = level;
        instrument.noteOff (60, 0);
        play (instrument, 0.1);
        instrument.displayState (level, frozen, 16);
        levelRight = sounding > 0.9f && level < 0.8f * sounding;
        std::printf ("  display state (Modern): bands %d, layer 1 frozen %s, layer 0 %s; level %.2f, 0.1 s into the release %.2f\n", modernBands,
                     frozen[1] ? "yes" : "no", frozen[0] ? "frozen" : "moving", sounding, level);
    }
    std::printf ("  display bands: shape 0 %d band(s) at x %.2f; a live speed change (1 -> 0.25) jumps %.4f s, then 1 s moves %.3f s\n", fullBands,
                 fullX, jump, advance);
    CHECK (offsetsRight);
    CHECK (fullBands == 1 && std::abs (fullX - gss::fullBandX) < 1e-6f);
    CHECK (jump < 0.12 && std::abs (advance - 0.25) < 0.03);
    CHECK (modernBands == 0 && frozenRight && levelRight);
}

// Classic (S3-5): the bands' playheads from the curves, at the grains' shape (0.3: the time
// engine's whole-sample band streams) and the tiles' (1.0): offsets (a low tone heard earlier,
// a high one later, by the curve at their bands' places, PRODUCT_SPEC §5 "positive = later"),
// freeze (a frozen band keeps sounding what it starts on), volume (within +-4 dB of the
// prototype's mapping, weaker the more vertical: none at shape 0); flat curves at the level of
// Modern; the A/B curve taking B where it is up; live changes (the volume going on, new offsets
// a new voice).
void testClassic()
{
    const auto db = [] (double p) { return 10.0 * std::log10 (p + 1e-30); };
    const int sr = 48000;
    const double lowHz = 200.0, highHz = 3000.0;
    gss::TimeBandLayoutTable layouts;
    gss::SlotAsset gated, steady;
    {
        const auto low = gatedSine (sr, 9.0, lowHz, 0.3f, 4.0, 4.5), high = gatedSine (sr, 9.0, highHz, 0.15f, 4.0, 4.5);
        const auto both = mix (low, high);
        gated = stereoAsset (both, both, sr);
        const auto lowS = gatedSine (sr, 9.0, lowHz, 0.3f, 0.0, 9.0), highS = gatedSine (sr, 9.0, highHz, 0.15f, 0.0, 9.0);
        const auto both2 = mix (lowS, highS);
        steady = stereoAsset (both2, both2, sr);
    }
    layouts.build (sr, gated.fftSize, gss::timeBandSemitones (0.6f));
    const auto base = [] (float shape, double start) {
        gss::InstrumentSettings s;
        s.layerMode = gss::LayerMode::classic;
        s.grains.shape = shape;
        s.grains.startSec = start;
        s.grains.spraySec = 0.02;
        s.snapStrength = 0.0f;
        s.releaseSec = 0.05;
        return s;
    };
    const double curveLow = gss::frequencyToCurveX (lowHz), curveHigh = gss::frequencyToCurveX (highHz);

    // Offsets: tilt +1, the low tone (x 0.27) heard about 0.9 s earlier, the high one (x 0.72) later.
    for (float shape : { 0.3f, 1.0f })
    {
        gss::InstrumentSettings flat = base (shape, 1.5), tilted = flat;
        tilted.curves.offset.tilt = 1.0f;
        const auto f = playOne (gated, nullptr, layouts, flat, 6.0, true), t = playOne (gated, nullptr, layouts, tilted, 6.0, true);
        const double lowShift = toneCentroid (t, sr, lowHz) - toneCentroid (f, sr, lowHz);
        const double highShift = toneCentroid (t, sr, highHz) - toneCentroid (f, sr, highHz);
        // Expected: the curve at the bands' places (tiles: one-semitone bands, about the tone's own).
        double lowWant = 2.0 * (2.0 * curveLow - 1.0), highWant = 2.0 * (2.0 * curveHigh - 1.0);
        if (shape < 0.6f)
        {
            const auto& layout = layouts.forShape (shape);
            lowWant = overToneBands (layout, sr, gated.fftSize, lowHz, [] (const gss::TimeBand& b) { return 2.0 * (2.0 * b.curveX - 1.0); });
            highWant = overToneBands (layout, sr, gated.fftSize, highHz, [] (const gss::TimeBand& b) { return 2.0 * (2.0 * b.curveX - 1.0); });
        }
        std::printf ("  Classic offsets at shape %.1f: the low tone %+.2f s (expected %+.2f), the high one %+.2f s (%+.2f)\n", shape, lowShift,
                     lowWant, highShift, highWant);
        CHECK (std::abs (lowShift - lowWant) < 0.2 && std::abs (highShift - highWant) < 0.2);
    }

    // Freeze: the high bands stand still on the gate they start in; the low ones move on.
    {
        gss::InstrumentSettings moving = base (0.3f, 4.1), frozen = moving;
        frozen.curves.freeze.numPoints = 2;
        frozen.curves.freeze.x = { 0.45f, 0.55f };
        frozen.curves.freeze.y = { -1.0f, 1.0f };
        const auto m = playOne (gated, nullptr, layouts, moving, 3.0, true), z = playOne (gated, nullptr, layouts, frozen, 3.0, true);
        const double highMoving = db (bandPower (m, sr, highHz, 1.2, 2.8)), highFrozen = db (bandPower (z, sr, highHz, 1.2, 2.8));
        const double lowMoving = db (bandPower (m, sr, lowHz, 1.2, 2.8)), lowFrozen = db (bandPower (z, sr, lowHz, 1.2, 2.8));
        std::printf ("  Classic freeze (high bands): the high tone after its gate %.1f dB frozen, %.1f moving; the low one %.1f / %.1f\n",
                     highFrozen, highMoving, lowFrozen, lowMoving);
        CHECK (highFrozen > highMoving + 20.0 && lowFrozen < highFrozen - 40.0);  // (the low tone's gate is over in both)
    }

    // Volume: tilt +1 (-5.5 dB at the low tone, +5.3 at the high one); none at shape 0.
    for (float shape : { 0.0f, 0.3f, 1.0f })
    {
        gss::InstrumentSettings flat = base (shape, 2.0), louder = flat;
        louder.curves.volume.tilt = 1.0f;
        const auto f = playOne (steady, nullptr, layouts, flat, 3.0, true), v = playOne (steady, nullptr, layouts, louder, 3.0, true);
        const double low = db (bandPower (v, sr, lowHz, 0.8, 2.8)) - db (bandPower (f, sr, lowHz, 0.8, 2.8));
        const double high = db (bandPower (v, sr, highHz, 0.8, 2.8)) - db (bandPower (f, sr, highHz, 0.8, 2.8));
        double lowWant = 12.0 * (2.0 * curveLow - 1.0), highWant = 12.0 * (2.0 * curveHigh - 1.0);
        if (shape < 0.6f)
        {
            const auto& layout = layouts.forShape (shape);
            const auto gainDb = [] (const gss::TimeBand& b) { return std::pow (10.0, 12.0 * (2.0 * b.curveX - 1.0) / 10.0); };  // power
            lowWant = 10.0 * std::log10 (overToneBands (layout, sr, steady.fftSize, lowHz, gainDb));
            highWant = 10.0 * std::log10 (overToneBands (layout, sr, steady.fftSize, highHz, gainDb));
        }
        std::printf ("  Classic volume at shape %.1f: the low tone %+.1f dB (expected %+.1f), the high one %+.1f (%+.1f)\n", shape, low, lowWant,
                     high, highWant);
        CHECK (std::abs (low - lowWant) < 4.0 && std::abs (high - highWant) < 4.0);
        if (shape == 0.0f)
            CHECK (std::abs (low) < 1.0 && std::abs (high) < 1.0);  // the vertical end: one band, the curve's middle
        if (shape == 1.0f)
            CHECK (std::abs (low - lowWant) < 1.5 && std::abs (high - highWant) < 1.5);
    }

    // Flat curves: Classic at the source's level in each range (on broadband sounds: a held tone's
    // level swings with its grains' phases); Modern's for comparison.
    const auto lowCluster = clusterSignal (sr, 9.0, 150.0, 400.0, 0.3f, 7), highCluster = clusterSignal (sr, 9.0, 2500.0, 5000.0, 0.15f, 8);
    const auto clusters = mix (lowCluster, highCluster);
    const gss::SlotAsset broad = stereoAsset (clusters, clusters, sr);
    double worst = 0.0;
    for (float shape : { 0.0f, 0.3f, 0.5f, 0.8f, 1.0f })
    {
        gss::InstrumentSettings classic = base (shape, 2.0), modern = classic;
        classic.grains.spraySec = modern.grains.spraySec = 0.15;
        modern.layerMode = gss::LayerMode::modern;
        const auto c = playOne (broad, nullptr, layouts, classic, 3.0, true), m = playOne (broad, nullptr, layouts, modern, 3.0, false);
        const double lowSource = db (rangePower (clusters, sr, 140.0, 420.0, 3.0, 5.0)), highSource = db (rangePower (clusters, sr, 2400.0, 5200.0, 3.0, 5.0));
        const double low = db (rangePower (c, sr, 140.0, 420.0, 0.8, 2.8)) - lowSource;
        const double high = db (rangePower (c, sr, 2400.0, 5200.0, 0.8, 2.8)) - highSource;
        const double lowModern = db (rangePower (m, sr, 140.0, 420.0, 0.8, 2.8)) - lowSource;
        const double highModern = db (rangePower (m, sr, 2400.0, 5200.0, 0.8, 2.8)) - highSource;
        std::printf ("  Classic (flat) at shape %.1f against the source: low %+.1f dB, high %+.1f (Modern %+.1f, %+.1f)\n", shape, low, high, lowModern,
                     highModern);
        worst = std::max ({ worst, std::abs (low), std::abs (high) });
    }
    CHECK (worst < 2.0);  // (Classic's grains: one cloud per band, fewer and louder than the layers')

    // A/B: B where the A/B curve is up (the high bands), A below.
    {
        const auto lowB = gatedSine (sr, 9.0, 250.0, 0.3f, 0.0, 9.0), highB = gatedSine (sr, 9.0, 3500.0, 0.15f, 0.0, 9.0);
        const auto bothB = mix (lowB, highB);
        const gss::SlotAsset b = stereoAsset (bothB, bothB, sr);
        for (float shape : { 0.3f, 1.0f })
        {
            gss::InstrumentSettings s = base (shape, 2.0);
            s.curves.mixB.numPoints = 2;
            s.curves.mixB.x = { 0.45f, 0.55f };
            s.curves.mixB.y = { -1.0f, 1.0f };
            const auto x = playOne (steady, &b, layouts, s, 3.0, true);
            const double aLow = db (bandPower (x, sr, lowHz, 0.8, 2.8)), bLow = db (bandPower (x, sr, 250.0, 0.8, 2.8));
            const double aHigh = db (bandPower (x, sr, highHz, 0.8, 2.8)), bHigh = db (bandPower (x, sr, 3500.0, 0.8, 2.8));
            // Expected: each band takes B by the curve at its place; a tone's share of B over its
            // bands (tiles: about one band; grains at 0.3: 28-semitone bands, crossfaded wide).
            double lowDiff = -100.0, highDiff = 100.0;
            if (shape < 0.6f)
            {
                const auto& layout = layouts.forShape (shape);
                const gss::Curve& m = s.curves.mixB;
                const auto keepB = [&m] (const gss::TimeBand& band) { return std::clamp (static_cast<double> (m.at (band.curveX)), 0.0, 1.0); };
                const auto keepA = [&m] (const gss::TimeBand& band) { return 1.0 - std::clamp (static_cast<double> (m.at (band.curveX)), 0.0, 1.0); };
                const auto share = [] (double v) { return 10.0 * std::log10 (std::max (v, 1e-12)); };
                lowDiff = share (overToneBands (layout, sr, b.fftSize, 250.0, keepB)) - share (overToneBands (layout, sr, steady.fftSize, lowHz, keepA));
                highDiff = share (overToneBands (layout, sr, b.fftSize, 3500.0, keepB)) - share (overToneBands (layout, sr, steady.fftSize, highHz, keepA));
            }
            std::printf ("  Classic A/B curve at shape %.1f: low A %.1f dB / B %.1f (B - A expected %.1f); high A %.1f / B %.1f (%.1f)\n", shape, aLow,
                         bLow, std::max (-99.0, lowDiff), aHigh, bHigh, std::min (99.0, highDiff));
            const auto near = [] (double measured, double expected) { return expected < -30.0 ? measured < -30.0 : expected > 30.0 ? measured > 30.0
                                                                                                                                  : std::abs (measured - expected) < 4.0; };
            CHECK (near (bLow - aLow, lowDiff) && near (bHigh - aHigh, highDiff));
        }
    }

    // Live: the volume curve goes on with the note (against the same note left flat, the same
    // grains: what changes is the bands' gains alone); new offsets take a new voice.
    {
        int volumeRestarts = -1, offsetRestarts = -1;
        gss::InstrumentSettings s = base (0.3f, 2.0);
        s.grains.spraySec = 0.15;
        const auto f = playOne (broad, nullptr, layouts, s, 3.0, true);
        const auto v = playOne (broad, nullptr, layouts, s, 3.0, true, &volumeRestarts, [] (double t, gss::InstrumentSettings& x) {
            x.curves.volume.tilt = t >= 1.5 ? 1.0f : 0.0f;
        });
        playOne (broad, nullptr, layouts, s, 3.0, true, &offsetRestarts, [] (double t, gss::InstrumentSettings& x) {
            x.curves.offset.tilt = t >= 1.5 ? 0.5f : 0.0f;
        });
        const double before = db (rangePower (v, sr, 2400.0, 5200.0, 0.5, 1.3)) - db (rangePower (f, sr, 2400.0, 5200.0, 0.5, 1.3));
        const double after = db (rangePower (v, sr, 2400.0, 5200.0, 1.9, 2.7)) - db (rangePower (f, sr, 2400.0, 5200.0, 1.9, 2.7));
        const double lowAfter = db (rangePower (v, sr, 140.0, 420.0, 1.9, 2.7)) - db (rangePower (f, sr, 140.0, 420.0, 1.9, 2.7));
        // Two offset changes 10 ms apart: the second (refused for the 40 ms) still taken later.
        int twiceRestarts = -1;
        playOne (broad, nullptr, layouts, s, 3.0, true, &twiceRestarts, [] (double t, gss::InstrumentSettings& x) {
            x.curves.offset.tilt = t >= 1.51 ? 0.8f : t >= 1.5 ? 0.5f : 0.0f;
        });
        // A jump asked for with no note sounding: not kept for the next note.
        int jumpRestarts = -1;
        {
            gss::Instrument instrument;
            instrument.prepare (broad, nullptr, layouts, nullptr, 256, 0, true);
            instrument.setSettings (s);
            instrument.setOffline (true);
            std::vector<float> l (256), r (256);
            instrument.jumpToStart();
            instrument.noteOn (60, 0, 1.0f, 0);
            for (int k = 0; k < 40; ++k)
                instrument.render (l.data(), r.data(), 256);
            jumpRestarts = instrument.stats().restarts;
        }
        std::printf ("  Classic live: volume curve %d restart(s), the high sounds %+.1f dB before it, %+.1f after (the low %+.1f); offset curve %d restart(s), "
                     "twice in 10 ms %d; a jump asked for before the note %d\n",
                     volumeRestarts, before, after, lowAfter, offsetRestarts, twiceRestarts, jumpRestarts);
        CHECK (twiceRestarts == 2 && jumpRestarts == 0);
        CHECK (volumeRestarts == 0 && std::abs (before) < 0.1 && after > 4.0 && lowAfter < -1.0 && offsetRestarts == 1);  // (the low sounds straddle a band that goes up)
    }
}

// Grains and voices (S3-6): onsets evenly spaced (no jitter) or at random; the attacks' grains
// read at a pitch ratio.
void testGrainExtras()
{
    const int sr = 48000;
    std::vector<float> ones (1 << 18, 1.0f);
    gss::GrainSource source;
    source.ring[0] = source.ring[1] = ones.data();
    source.mask = ones.size() - 1;
    source.validFrom = 0;
    source.readyEnd = static_cast<std::int64_t> (ones.size());
    gss::GrainEngine engine;
    engine.prepare (sr, 4);
    const auto starts = [&] (float jitter) {
        gss::GrainSettings s;
        s.overlap = 0.5f;  // apart
        s.lengthJitter = 0.0f;
        s.onsetJitter = jitter;
        s.startSec = 1.0;
        s.preroll = false;
        engine.start (s, 9, 1);
        std::vector<float> l (static_cast<std::size_t> (2 * sr), 0.0f), r (l.size(), 0.0f);
        engine.render (&source, l.data(), r.data(), static_cast<int> (l.size()));
        std::vector<double> at;
        for (std::size_t i = 1; i < l.size(); ++i)
            if (l[i] != 0.0f && l[i - 1] == 0.0f)
                at.push_back (static_cast<double> (i));
        double lo = 1e18, hi = 0.0;
        for (std::size_t i = 1; i < at.size(); ++i)
        {
            lo = std::min (lo, at[i] - at[i - 1]);
            hi = std::max (hi, at[i] - at[i - 1]);
        }
        return std::make_pair (lo, hi);
    };
    const auto [evenLo, evenHi] = starts (0.0f);
    const auto [randomLo, randomHi] = starts (1.0f);
    std::printf ("  grains' onsets evenly spaced: gaps %.0f .. %.0f samples; at random: %.0f .. %.0f\n", evenLo, evenHi, randomLo, randomHi);
    CHECK (evenHi - evenLo <= 2.0 && randomHi > 2.0 * randomLo);

    // A pitch ratio of 2: a 1 kHz tone comes out at 2 kHz.
    std::vector<float> tone (1 << 18);
    for (std::size_t i = 0; i < tone.size(); ++i)
        tone[i] = static_cast<float> (0.5 * std::sin (6.283185307179586 * 1000.0 * static_cast<double> (i) / sr));
    source.ring[0] = source.ring[1] = tone.data();
    gss::GrainSettings s;
    s.shape = 0.4f;
    s.startSec = 1.0;
    s.spraySec = 0.0;
    s.pitchRatio = 2.0f;
    engine.start (s, 3, 1);
    std::vector<float> l (static_cast<std::size_t> (sr), 0.0f), r (l.size(), 0.0f);
    engine.render (&source, l.data(), r.data(), static_cast<int> (l.size()));
    const double hz = dominantHz (l, sr);
    std::printf ("  grains at a pitch ratio of 2: a 1 kHz tone at %.0f Hz\n", hz);
    CHECK (std::abs (hz - 2000.0) < 20.0);
}

// The voice's extras (S3-6): a fixed seed repeats every note; the stereo width; the tonal /
// noise balance; freeze on release; the filter (its type, the key and velocity moving its
// cutoff); the unpitched share following the key, and snapped into it; snap speed.
// White noise through four band passes at hz (Q 2): steep-sided, unpitched.
std::vector<float> bandNoise (int sr, double seconds, double hz, double level, unsigned seed)
{
    std::mt19937 rng (seed);
    std::normal_distribution<double> n (0.0, 1.0);
    std::vector<float> out (static_cast<std::size_t> (seconds * sr));
    const double w0 = 6.283185307179586 * hz / sr, alpha = std::sin (w0) / (2.0 * 2.0), cw = std::cos (w0);
    const double b0 = alpha / (1.0 + alpha), a1 = -2.0 * cw / (1.0 + alpha), a2 = (1.0 - alpha) / (1.0 + alpha);
    double x1[4] {}, x2[4] {}, y1[4] {}, y2[4] {};
    for (auto& v : out)
    {
        double x = n (rng);
        for (int s = 0; s < 4; ++s)
        {
            const double y = b0 * x - b0 * x2[s] - a1 * y1[s] - a2 * y2[s];
            x2[s] = x1[s];
            x1[s] = x;
            y2[s] = y1[s];
            y1[s] = y;
            x = y;
        }
        v = static_cast<float> (level * x);
    }
    return out;
}

void testVoiceExtras()
{
    const auto db = [] (double p) { return 10.0 * std::log10 (p + 1e-30); };
    const int sr = 48000;
    gss::TimeBandLayoutTable layouts;
    // A tone (pitched) and a band of noise (unpitched), steady.
    std::vector<float> l (static_cast<std::size_t> (9 * sr)), r (l.size());
    {
        std::mt19937 rng (21);
        std::normal_distribution<double> n (0.0, 1.0);
        double lp1 = 0.0, lp2 = 0.0, hp = 0.0, prev = 0.0;
        for (std::size_t i = 0; i < l.size(); ++i)
        {
            // White noise band-passed around 2.5 kHz (two one-pole sections), plus a 440 Hz tone.
            const double w = n (rng);
            hp = 0.9 * (hp + w - prev);
            prev = w;
            lp1 += 0.35 * (hp - lp1);
            lp2 += 0.35 * (lp1 - lp2);
            const double tone = 0.25 * std::sin (6.283185307179586 * 440.0 * static_cast<double> (i) / sr);
            l[i] = static_cast<float> (tone + 0.25 * lp2);
            r[i] = static_cast<float> (0.7 * tone + 0.25 * lp2);
        }
    }
    const gss::SlotAsset asset = stereoAsset (l, r, sr);
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    const auto base = [] (float shape) {
        gss::InstrumentSettings s;
        s.grains.shape = shape;
        s.grains.startSec = 2.0;
        s.snapStrength = 0.0f;
        s.releaseSec = 0.05;
        return s;
    };
    const auto play = [&] (const gss::InstrumentSettings& s, int key, int steps, float velocity, double seconds, std::vector<float>* right = nullptr) {
        gss::Instrument instrument;
        instrument.prepare (asset, layouts, nullptr);
        instrument.setSettings (s);
        instrument.setOffline (true);
        std::vector<float> a (static_cast<std::size_t> (seconds * sr)), b (a.size());
        instrument.noteOn (key, steps, velocity, 0);
        for (std::size_t at = 0; at < a.size(); at += 256)
        {
            const int n = static_cast<int> (std::min<std::size_t> (256, a.size() - at));
            instrument.render (a.data() + at, b.data() + at, n);
        }
        if (right != nullptr)
            *right = b;
        return a;
    };
    const auto tone = [&] (const std::vector<float>& x) { return db (bandPower (x, sr, 440.0, 0.6, 2.6)); };
    const auto noise = [&] (const std::vector<float>& x, double lo, double hi) { return db (rangePower (x, sr, lo, hi, 0.6, 2.6)); };

    // A fixed seed: two notes the same, sample for sample (and without it, not).
    {
        const auto twoNotes = [&] (bool fixed) {
            gss::InstrumentSettings s = base (0.3f);
            s.fixedSeed = fixed;
            gss::Instrument instrument;
            instrument.prepare (asset, layouts, nullptr);
            instrument.setSettings (s);
            instrument.setOffline (true);
            const double later = 256.0 * 200 / sr;  // (on the block grid)
            const auto notes = playPhrase (instrument, { { 60, 0, 0.0, 0.5 }, { 60, 0, later, 0.5 } }, sr, 2.0, 256);
            const std::size_t half = static_cast<std::size_t> (sr) / 2;
            const auto first = static_cast<std::size_t> (0.1 * sr), second = first + 256 * 200;
            return std::equal (notes.begin() + static_cast<std::ptrdiff_t> (first), notes.begin() + static_cast<std::ptrdiff_t> (first + half / 2),
                               notes.begin() + static_cast<std::ptrdiff_t> (second));
        };
        const bool same = twoNotes (true), differ = ! twoNotes (false);
        std::printf ("  voice: fixed seed: two notes %s; without it %s\n", same ? "the same" : "DIFFERENT", differ ? "different" : "THE SAME");
        CHECK (same && differ);
    }

    // The width: 0 mono, 2 twice the sides.
    {
        gss::InstrumentSettings s = base (0.3f);
        std::vector<float> r1, r0, r2;
        const auto w1 = play (s, 60, 0, 1.0f, 1.5, &r1);
        s.width = 0.0f;
        const auto w0 = play (s, 60, 0, 1.0f, 1.5, &r0);
        s.width = 2.0f;
        const auto w2 = play (s, 60, 0, 1.0f, 1.5, &r2);
        double side1 = 0.0, side0 = 0.0, side2 = 0.0;
        for (std::size_t i = static_cast<std::size_t> (0.5 * sr); i < w1.size(); ++i)
        {
            side1 += std::pow (w1[i] - r1[i], 2.0);
            side0 += std::pow (w0[i] - r0[i], 2.0);
            side2 += std::pow (w2[i] - r2[i], 2.0);
        }
        std::printf ("  voice: width 0: sides %.2e (1: %.2e); width 2: %.1f dB more sides\n", side0, side1, db (side2) - db (side1));
        CHECK (side0 < 1e-12 * side1 && std::abs (db (side2) - db (side1) - 6.02) < 0.1);
    }

    // The balance: the pitched share or the noise alone (grains and tiles).
    for (float shape : { 0.3f, 1.0f })
    {
        gss::InstrumentSettings s = base (shape);
        const auto both = play (s, 60, 0, 1.0f, 3.0);
        s.pitchedGain = 0.0f;
        const auto noiseOnly = play (s, 60, 0, 1.0f, 3.0);
        s.pitchedGain = 1.0f;
        s.noiseGain = 0.0f;
        const auto toneOnly = play (s, 60, 0, 1.0f, 3.0);
        std::printf ("  voice: balance at shape %.1f: the tone %.1f dB (noise alone %.1f, tone alone %.1f); the noise %.1f (%.1f, %.1f)\n", shape,
                     tone (both), tone (noiseOnly), tone (toneOnly), noise (both, 2000, 3000), noise (noiseOnly, 2000, 3000), noise (toneOnly, 2000, 3000));
        CHECK (tone (noiseOnly) < tone (both) - 15.0 && std::abs (tone (toneOnly) - tone (both)) < 1.5);
        CHECK (noise (toneOnly, 2000, 3000) < noise (both, 2000, 3000) - 10.0 && std::abs (noise (noiseOnly, 2000, 3000) - noise (both, 2000, 3000)) < 1.5);
    }

    // Freeze on release: the playhead stands still once the key is let go.
    {
        const auto mainAfterRelease = [&] (bool freeze) {
            gss::InstrumentSettings s = base (0.3f);
            s.freezeOnRelease = freeze;
            s.releaseSec = 1.0;
            gss::Instrument instrument;
            instrument.prepare (asset, layouts, nullptr);
            instrument.setSettings (s);
            instrument.setOffline (true);
            std::vector<float> a (256), b (256);
            instrument.noteOn (60, 0, 1.0f, 0);
            for (int k = 0; k < 100; ++k)
                instrument.render (a.data(), b.data(), 256);
            instrument.noteOff (60, 0);
            for (int k = 0; k < 10; ++k)
                instrument.render (a.data(), b.data(), 256);
            double first = 0.0, later = 0.0, at[16], spray[16];
            float gains[16];
            instrument.displayPlayheads (first, at, spray, gains, 16);
            for (int k = 0; k < 50; ++k)
                instrument.render (a.data(), b.data(), 256);
            instrument.displayPlayheads (later, at, spray, gains, 16);
            return later - first;
        };
        const double frozen = mainAfterRelease (true), moving = mainAfterRelease (false);
        std::printf ("  voice: after the release the playhead moves %.3f s frozen, %.3f s not\n", frozen, moving);
        CHECK (std::abs (frozen) < 1e-6 && moving > 0.2);
    }

    // The filter: low pass at 800 Hz keeps the tone, cuts the noise; high pass the other way;
    // the key and the velocity move the cutoff.
    {
        gss::InstrumentSettings s = base (0.3f);
        const auto open = play (s, 60, 0, 1.0f, 3.0);
        s.filter = gss::InstrumentSettings::Filter::lowPass;
        s.filterHz = 800.0f;
        const auto low = play (s, 60, 0, 1.0f, 3.0);
        s.filter = gss::InstrumentSettings::Filter::highPass;
        const auto high = play (s, 60, 0, 1.0f, 3.0);
        s.filter = gss::InstrumentSettings::Filter::lowPass;
        s.filterHz = 1250.0f;  // the noise at 2.5 kHz an octave above
        s.filterKeyTrack = 1.0f;
        const auto keyed = play (s, 72, 0, 1.0f, 3.0);  // an octave up: the cutoff at 2.5 kHz
        const auto unkeyed = play (s, 60, 0, 1.0f, 3.0);
        s.filterKeyTrack = 0.0f;
        s.filterHz = 5000.0f;
        s.filterVelocity = 1.0f;
        const auto soft = play (s, 60, 0, 0.5f, 3.0);  // half velocity: two octaves down, 1.25 kHz
        const auto loud = play (s, 60, 0, 1.0f, 3.0);
        // The level's depth (the Velocity knob) leaves the filter's alone (2026-11-07: the filter
        // read the level, so at depth 0 it never moved): at depth 0 the soft note as loud as the
        // loud one, its cutoff as far down.
        s.velocityDepth = 0.0f;
        const auto softFlat = play (s, 60, 0, 0.5f, 3.0);
        s.velocityDepth = 1.0f;
        std::printf ("  voice: velocity 0.5 against 1: tone %+.1f dB (depth 1), %+.1f dB (depth 0); noise at depth 0 %+.1f dB against open\n",
                     tone (soft) - tone (loud), tone (softFlat) - tone (loud), noise (softFlat, 2000, 3000) - noise (open, 2000, 3000));
        CHECK (std::abs (tone (soft) - tone (loud) + 6.02) < 1.0 && std::abs (tone (softFlat) - tone (loud)) < 1.0);
        CHECK (noise (softFlat, 2000, 3000) < noise (open, 2000, 3000) - 6.0);
        std::printf ("  voice: filter: low pass 800 Hz: tone %+.1f dB, noise %+.1f; high pass: tone %+.1f, noise %+.1f; key +12 against 0: "
                     "noise %+.1f dB; velocity 0.5: noise %+.1f dB against open\n",
                     tone (low) - tone (open), noise (low, 2000, 3000) - noise (open, 2000, 3000), tone (high) - tone (open),
                     noise (high, 2000, 3000) - noise (open, 2000, 3000), noise (keyed, 2000, 3000) - noise (unkeyed, 2000, 3000),
                     noise (soft, 2000, 3000) - noise (open, 2000, 3000));
        CHECK (std::abs (tone (low) - tone (open)) < 1.0 && noise (low, 2000, 3000) < noise (open, 2000, 3000) - 12.0);
        CHECK (tone (high) < tone (open) - 4.0 && std::abs (noise (high, 2000, 3000) - noise (open, 2000, 3000)) < 1.5);
        CHECK (noise (keyed, 2000, 3000) > noise (unkeyed, 2000, 3000) + 5.0 && noise (soft, 2000, 3000) < noise (open, 2000, 3000) - 6.0);
    }

    // The noise following the key: four scale steps up from A (A major: E, seven semitones), a
    // band of noise round 1.2 kHz up by them too at follow 1 (to 1.8 kHz), where it stays at 0
    // (grains, tiles).
    const auto band = bandNoise (sr, 9.0, 1200.0, 0.02, 31);
    const gss::SlotAsset banded = stereoAsset (band, band, sr);
    const auto playBanded = [&] (const gss::InstrumentSettings& s, int key, int steps) {
        gss::Instrument instrument;
        instrument.prepare (banded, layouts, nullptr);
        instrument.setSettings (s);
        instrument.setOffline (true);
        auto x = playPhrase (instrument, { { key, steps, 0.0, 3.0 } }, sr, 3.0, 256);
        x.resize (x.size() / 2);
        return x;
    };
    for (float shape : { 0.3f, 1.0f })
    {
        gss::InstrumentSettings s = base (shape);
        const auto stays = playBanded (s, 64, 4);
        s.noiseFollow = 1.0f;
        const auto follows = playBanded (s, 64, 4);
        const double up = 1.4983;  // 2^(7/12)
        const auto at = [&] (const std::vector<float>& x, double hz) { return noise (x, hz * 0.94, hz * 1.06); };
        std::printf ("  voice: noise follow at shape %.1f: at 1.2 kHz %.1f dB -> %.1f; at 1.8 kHz %.1f -> %.1f\n", shape, at (stays, 1200.0),
                     at (follows, 1200.0), at (stays, 1200.0 * up), at (follows, 1200.0 * up));
        CHECK (at (follows, 1200.0 * up) > at (stays, 1200.0 * up) + 10.0 && at (follows, 1200.0) < at (stays, 1200.0) - 10.0);
    }

    // Noise snap: the noise pulled onto the key's notes: more of it near A major's notes than
    // between them (round the semitones off the key), where without snap the two are alike.
    {
        const auto contrast = [&] (const std::vector<float>& x) {
            double on = 0.0, off = 0.0;
            for (int midi = 76; midi <= 96; ++midi)  // E5 .. C7, round the band
            {
                const double hz = 440.0 * std::exp2 ((midi - 69) / 12.0);
                const double p = rangePower (x, sr, hz * std::exp2 (-0.2 / 12.0), hz * std::exp2 (0.2 / 12.0), 0.6, 2.6);
                const int pc = midi % 12;
                const bool inKey = pc == 9 || pc == 11 || pc == 1 || pc == 2 || pc == 4 || pc == 6 || pc == 8;
                (inKey ? on : off) += p / (inKey ? 7.0 : 5.0);
            }
            return db (on) - db (off);
        };
        gss::InstrumentSettings s = base (1.0f);
        const double free = contrast (playBanded (s, 60, 0));
        s.noiseSnap = 1.0f;
        const double snapped = contrast (playBanded (s, 60, 0));
        std::printf ("  voice: noise snap: the key's notes against the others %+.1f dB, snapped %+.1f dB\n", free, snapped);
        CHECK (std::abs (free) < 2.0 && snapped > free + 3.0);
    }

    // Snap speed: a tone 30 cents sharp of A4 with a 5 Hz vibrato of +-40 cents. At once, the
    // corrections cancel the vibrato (they swing with it); at 300 ms they hardly swing (the
    // vibrato passes) but still pull the 30 cents in.
    {
        std::vector<float> v (static_cast<std::size_t> (5 * sr));
        double phase = 0.0;
        for (std::size_t i = 0; i < v.size(); ++i)
        {
            const double t = static_cast<double> (i) / sr;
            const double cents = 30.0 + 40.0 * std::sin (6.283185307179586 * 5.0 * t);
            phase += 6.283185307179586 * 440.0 * std::exp2 (cents / 1200.0) / sr;
            v[i] = static_cast<float> (0.3 * std::sin (phase));
        }
        const auto corrections = [&] (double retune, double& mean, double& swing) {
            gss::AssetBuildOptions options = engineOptions();
            options.retuneMs = retune;
            const float* channels[2] = { v.data(), v.data() };
            const gss::SlotAsset a = gss::buildSlotAsset (channels, 2, static_cast<int> (v.size()), sr, gss::Key { 9, gss::Mode::major }, options);
            std::vector<double> c;
            for (int m = a.numFrames / 4; m < a.numFrames * 3 / 4; ++m)
                for (std::uint32_t r = a.regionStart[static_cast<std::size_t> (m)]; r < a.regionStart[static_cast<std::size_t> (m) + 1]; ++r)
                    if (a.regionPc[r] == 9 && std::abs (a.regionHz[r] - 445.0f) < 20.0f)
                        c.push_back (gss::dsp::halfToFloat (a.regionCorrection[r]));
            mean = 0.0;
            for (double x : c)
                mean += x / static_cast<double> (std::max<std::size_t> (1, c.size()));
            swing = 0.0;
            for (double x : c)
                swing += (x - mean) * (x - mean) / static_cast<double> (std::max<std::size_t> (1, c.size()));
            swing = std::sqrt (swing);
            return gss::validateSlotAsset (a).empty() && c.size() > 20;
        };
        double meanAtOnce = 0.0, swingAtOnce = 0.0, meanSlow = 0.0, swingSlow = 0.0;
        const bool okAtOnce = corrections (0.0, meanAtOnce, swingAtOnce), okSlow = corrections (300.0, meanSlow, swingSlow);
        std::printf ("  snap speed: corrections at once %.2f st (swing %.2f), at 300 ms %.2f (swing %.2f)\n", meanAtOnce, swingAtOnce, meanSlow, swingSlow);
        CHECK (okAtOnce && okSlow && swingAtOnce > 0.15 && swingSlow < 0.5 * swingAtOnce && meanSlow < -0.15 && std::abs (meanSlow - meanAtOnce) < 0.15);
    }
}

// Pitch random (S3-6): each grain (and tile) a scale step up or down at random, or none: a held
// A4 in A major also at G#4 and B4, each about a third of the power (always in the key).
void testRandomSteps()
{
    const auto db = [] (double p) { return 10.0 * std::log10 (p + 1e-30); };
    const int sr = 48000;
    const auto a4 = sine (440.0, sr, 9 * sr, 0.3f);
    const gss::SlotAsset asset = stereoAsset (a4, a4, sr);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    for (float shape : { 0.3f, 1.0f })
    {
        double at[2][3] {};
        for (int r = 0; r < 2; ++r)
        {
            gss::InstrumentSettings s;
            s.grains.shape = shape;
            s.grains.startSec = 2.0;
            s.snapStrength = 0.0f;
            s.randomSteps = r;
            s.quality = gss::InstrumentSettings::Quality::high;  // (more tiles: a long tile's step is a draw for 0.8 s)
            gss::Instrument instrument;
            instrument.prepare (asset, nullptr, layouts, nullptr, 256, 0, false, 1);
            instrument.setSettings (s);
            instrument.setOffline (true);
            auto x = playPhrase (instrument, { { 60, 0, 0.0, 5.0 } }, sr, 5.0, 256);
            x.resize (x.size() / 2);
            const double hz[] { 415.3, 440.0, 493.9 };
            for (int i = 0; i < 3; ++i)
                at[r][i] = db (rangePower (x, sr, hz[i] * 0.972, hz[i] * 1.028, 0.6, 4.6));  // (a semitone apart: narrow)
        }
        const double total = 10.0 * std::log10 (std::pow (10.0, at[1][0] / 10.0) + std::pow (10.0, at[1][1] / 10.0) + std::pow (10.0, at[1][2] / 10.0));
        std::printf ("  pitch random at shape %.1f: G#4 %.1f dB, A4 %.1f, B4 %.1f (none: %.1f / %.1f / %.1f)\n", shape, at[1][0], at[1][1], at[1][2],
                     at[0][0], at[0][1], at[0][2]);
        bool thirds = true;
        for (int i = 0; i < 3; ++i)
            thirds = thirds && std::abs (at[1][i] - (total - 4.77)) < 3.0;
        CHECK (thirds && at[0][0] < at[0][1] - 12.0 && at[0][2] < at[0][1] - 12.0 && std::abs (total - at[0][1]) < 2.0);  // (grains: their spread)
    }
}

// Level matching counts the attacks (S3-4; the stored STFT is of the rest; it used to leave them
// out and turn a plucked arpeggio up by the difference between its whole and its decays, +8 dB).
// Attacks over a held tone, as strong overall as a steady A (no frame quiet enough for the
// gate): B gets about no gain (+6.9 dB without the attacks). Sparse plucks with silence between
// them: the gate leaves the silences out (judged by what sounds, as loudness meters do), so B
// is turned down a little, never up (+20.6 dB without the attacks). The attacks' energy is on
// the rest's scale: the same sound built without splitting them measures the same. Measured
// once (built, read from the file), the same value.
void testMatchWithAttacks()
{
    const int sr = 48000;
    const int n = 8 * sr;
    const gss::Key key { 9, gss::Mode::major };
    std::vector<float> pad (static_cast<std::size_t> (n));
    double padPower = 0.0;
    for (int i = 0; i < n; ++i)
    {
        pad[static_cast<std::size_t> (i)] = static_cast<float> (0.2 * std::sin (6.283185307179586 * 330.0 * i / sr));
        padPower += static_cast<double> (pad[static_cast<std::size_t> (i)]) * pad[static_cast<std::size_t> (i)];
    }
    gss::AssetBuildOptions options = engineOptions();
    options.splitTransients = true;
    const float* a[2] = { pad.data(), pad.data() };
    const gss::SlotAsset steady = gss::buildSlotAsset (a, 2, n, sr, key, options);
    // Plucks as strong overall as the pad.
    const auto pluck = [&] (double burst, double period, double tone, double toneDecay) {
        std::vector<float> x (static_cast<std::size_t> (n));
        std::mt19937 rng (4);
        std::normal_distribution<double> noise (0.0, 1.0);
        double power = 0.0;
        for (int i = 0; i < n; ++i)
        {
            const double t = static_cast<double> (i) / sr;
            const double since = std::fmod (t, period);
            const double toneLevel = toneDecay > 0.0 ? tone * std::exp (-since / toneDecay) : tone;
            x[static_cast<std::size_t> (i)] = static_cast<float> (burst * std::exp (-since / 0.006) * noise (rng) + toneLevel * std::sin (6.283185307179586 * 440.0 * t));
            power += static_cast<double> (x[static_cast<std::size_t> (i)]) * x[static_cast<std::size_t> (i)];
        }
        const float scale = static_cast<float> (std::sqrt (padPower / power));
        for (auto& v : x)
            v *= scale;
        return x;
    };
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, steady.fftSize, gss::timeBandSemitones (0.6f));
    const auto gainFor = [&] (const gss::SlotAsset& b) {
        gss::Instrument instrument;
        instrument.prepare (steady, &b, layouts, nullptr);
        return 20.0 * std::log10 (instrument.matchGainB());
    };
    // Attack power four times the held tone's.
    const auto denseSound = pluck (0.91, 0.125, 0.1, 0.0);
    const float* d[2] = { denseSound.data(), denseSound.data() };
    const gss::SlotAsset dense = gss::buildSlotAsset (d, 2, n, sr, key, options);
    const auto sparseSound = pluck (1.0, 0.25, 0.05, 0.08);
    const float* s[2] = { sparseSound.data(), sparseSound.data() };
    const gss::SlotAsset sparse = gss::buildSlotAsset (s, 2, n, sr, key, options);
    const double denseDb = gainFor (dense), sparseDb = gainFor (sparse);
    // The same sounds with the attacks left in the STFT.
    gss::AssetBuildOptions whole = options;
    whole.splitTransients = false;
    const gss::SlotAsset denseWhole = gss::buildSlotAsset (d, 2, n, sr, key, whole);
    const gss::SlotAsset sparseWhole = gss::buildSlotAsset (s, 2, n, sr, key, whole);
    const double denseSplitDb = 10.0 * std::log10 (dense.loudness / denseWhole.loudness);
    const double sparseSplitDb = 10.0 * std::log10 (sparse.loudness / sparseWhole.loudness);
    // Read back from the file: measured again, the same.
    MemorySink sink;
    CHECK (gss::writeSlotAsset (dense, sink));
    MemorySource source (sink.bytes);
    gss::SlotAsset back;
    std::string error;
    CHECK (gss::readSlotAsset (source, back, error));
    // Changed by hand (not measured): measured when prepared.
    gss::SlotAsset byHand = dense;
    byHand.loudness = -1.0;
    std::printf ("  level matching with attacks: attacks over a held tone %+.1f dB, sparse plucks %+.1f dB; split / not split %+.2f / %+.2f dB; "
                 "read back %s, unmeasured %+.1f dB\n",
                 denseDb, sparseDb, denseSplitDb, sparseSplitDb, back.loudness == dense.loudness ? "the same" : "different", gainFor (byHand));
    CHECK (! dense.transient.empty() && ! sparse.transient.empty() && denseWhole.transient.empty());
    CHECK (std::abs (denseDb) < 1.5 && sparseDb < 0.5 && sparseDb > -6.0);
    CHECK (std::abs (denseSplitDb) < 1.0 && std::abs (sparseSplitDb) < 1.0);
    CHECK (dense.loudness > 0.0 && back.loudness == dense.loudness && gainFor (byHand) == denseDb);
}

// The level gains follow each layer's own position: a tone (one layer holds it, the layers keep
// nearly all its power) then noise (several layers overlap on it, they keep much less); with
// the main playhead on the tone and half the layers on the noise, the tiles' gain is what the
// share tables give at the layers' positions, and differs from the main playhead's alone.
void testLayerLevelTargets()
{
    const int sr = 48000, half = 3 * sr;
    std::vector<float> l (static_cast<std::size_t> (2 * half)), r;
    std::mt19937 rng (5);
    std::uniform_real_distribution<float> uni (-1.0f, 1.0f);
    for (int i = 0; i < 2 * half; ++i)
        l[static_cast<std::size_t> (i)] = i < half ? static_cast<float> (0.3 * std::sin (6.283185307179586 * 440.0 * i / sr)) : 0.3f * uni (rng);
    r = l;
    gss::AssetBuildOptions options;
    options.splitTransients = false;
    options.nmfIterations = 120;
    const float* in[2] = { l.data(), r.data() };
    const gss::SlotAsset asset = gss::buildSlotAsset (in, 2, 2 * half, sr, gss::Key { 9, gss::Mode::major }, options);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    gss::InstrumentSettings s;
    s.grains.shape = 1.0f;
    s.grains.startSec = 1.0;
    s.grains.speed = 0.0;  // the positions hold still
    for (int k = asset.numLayers / 2; k < asset.numLayers; ++k)
        s.layers[static_cast<std::size_t> (k)].offsetSec = -3.0;  // read 3 s later: the noise
    gss::Instrument instrument;
    instrument.prepare (asset, layouts, nullptr);
    instrument.setSettings (s);
    instrument.setOffline (true);
    playPhrase (instrument, { { 60, 0, 0.0, 1.0 } }, sr, (256.0 + 40 * 256.0) / sr, 256);  // the level ramped to its target
    const double got = instrument.tilesLevelForTests();
    gss::LayerShareTable table;
    table.build (asset);
    const auto expectedAt = [&] (bool apart) {
        double target = 0.0, held = 0.0, each[gss::InstrumentSettings::maxLayers] {};
        for (int k = 0; k < asset.numLayers; ++k)
        {
            const double at = 1.0 + (apart && k >= asset.numLayers / 2 ? 3.0 : 0.0);
            double frame = 0.0, all = 0.0;
            table.energies (at, 0.15 + 0.1, true, frame, all, each);
            const double share = frame > 1e-20 ? std::clamp (all / frame, 0.05, 1.0) : 1.0;
            target += each[k] / share;
            held += each[k];
        }
        return std::sqrt (target / held);
    };
    const double expected = expectedAt (true), together = expectedAt (false);
    // Half the layers past the sample's end instead: silent there, they count for nothing (the
    // gain is the other half's alone, on the tone).
    for (int k = asset.numLayers / 2; k < asset.numLayers; ++k)
        s.layers[static_cast<std::size_t> (k)].offsetSec = -20.0;
    gss::Instrument past;
    past.prepare (asset, layouts, nullptr);
    past.setSettings (s);
    past.setOffline (true);
    playPhrase (past, { { 60, 0, 0.0, 1.0 } }, sr, (256.0 + 40 * 256.0) / sr, 256);
    double target = 0.0, held = 0.0, each[gss::InstrumentSettings::maxLayers] {};
    for (int k = 0; k < asset.numLayers / 2; ++k)
    {
        double frame = 0.0, all = 0.0;
        table.energies (1.0, 0.15 + 0.1, true, frame, all, each);
        target += each[k] / (frame > 1e-20 ? std::clamp (all / frame, 0.05, 1.0) : 1.0);
        held += each[k];
    }
    const double pastGot = past.tilesLevelForTests(), pastExpected = std::sqrt (target / held);
    std::printf ("  layer level targets: tiles' gain %.3f with half the layers on the noise (from the tables there %.3f; all on the tone %.3f); "
                 "half past the end %.3f (%.3f)\n", got, expected, together, pastGot, pastExpected);
    CHECK (std::abs (got / expected - 1.0) < 0.02 && std::abs (expected / together - 1.0) > 0.1);
    CHECK (std::abs (pastGot / pastExpected - 1.0) < 0.02);
}

// The attacks' groups on a made-up asset: two layers with the same template, so a layer's
// share is its activation's part alone; layer 1 holds the first half of the attacks, layer 0
// the second. Layer 1 on its own, reading the first half, is the whole transient part, sample
// for sample (the filter's delay made up exactly, at gain 1); at the main playhead, in the
// second half, it is silent; with the attacks shared evenly it gets its fair part, half their
// power.
void testTransientGroups()
{
    const int sr = 48000;
    gss::SlotAsset a;
    a.sampleRate = sr;
    a.fftSize = 2048;
    a.hop = 512;
    a.numSamples = 4 * sr;
    a.numFrames = (a.numSamples + a.hop - 1) / a.hop + 1;
    a.numBins = a.fftSize / 2 + 1;
    a.numLayers = 2;
    a.W.assign (static_cast<std::size_t> (a.numBins) * 2, 1.0f);
    a.transient.assign (2 * a.transientStride(), gss::dsp::floatToHalf (0.0f));
    std::mt19937 rng (9);
    std::uniform_real_distribution<float> uni (-0.3f, 0.3f);
    // Bursts of 60 ms every quarter second, silence between (where the filter skips its work).
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < a.numSamples; ++i)
        {
            const double t = std::fmod (i / static_cast<double> (sr), 0.25);
            a.transient[static_cast<std::size_t> (c) * a.transientStride() + gss::SlotAsset::transientLead + static_cast<std::size_t> (i)]
                = gss::dsp::floatToHalf (t < 0.06 ? uni (rng) * static_cast<float> (std::exp (-t / 0.02)) : 0.0f);
        }
    a.transientSpectrum.assign (static_cast<std::size_t> (gss::SlotAsset::transientSpectrumSize / 2 + 1), 1.0f);
    const auto frames = static_cast<std::size_t> (a.numFrames);
    const auto activations = [&] (bool split) {
        a.transientH.assign (2 * frames, 1.0f);
        if (split)
            for (std::size_t m = 0; m < frames; ++m)
            {
                const bool first = m < frames / 2;
                a.transientH[m] = first ? 0.0f : 1.0f;           // layer 0: the second half
                a.transientH[frames + m] = first ? 1.0f : 0.0f;  // layer 1: the first half
            }
    };
    gss::GrainSettings g;
    g.shape = 0.3f;
    g.startSec = 3.0;  // the second half
    g.spraySec = 0.0;
    const int count = sr;
    const std::uint64_t seed = 77;
    const auto render = [&] (double offset, bool groups) {
        gss::GrainProgram programs[2];
        programs[0].gain = 0.0f;  // muted: layer 1 alone
        programs[1].offsetSec = offset;
        const std::int8_t groupOf[2] { 0, 1 };
        std::vector<float> l (static_cast<std::size_t> (count), 0.0f), r (l.size(), 0.0f);
        if (groups)
        {
            gss::TransientGroups tg;
            tg.prepare (a);
            tg.start (g, 1.0f, 2, seed, programs, groupOf);
            for (int at = 0; at < count; at += 100)  // blocks that do not divide the filter's hop
                tg.render (l.data() + at, r.data() + at, std::min (100, count - at));
        }
        else
        {
            gss::TransientStream ts;  // as the group runs it: two layers' grains (at least three, of two), its seed
            ts.prepare (a);
            ts.start (g, 1.0f, 2, seed + 0x9e3779b97f4a7c15ull, &programs[1]);
            ts.render (l.data(), r.data(), count);
        }
        return l;
    };
    const auto power = [] (const std::vector<float>& x) {
        double sum = 0.0;
        for (float v : x)
            sum += static_cast<double> (v) * v;
        return sum;
    };
    activations (true);
    const auto whole = render (-2.0, false), alone = render (-2.0, true), atMain = render (0.0, true);
    double worst = 0.0, peak = 0.0;
    for (std::size_t i = 0; i < whole.size(); ++i)
    {
        worst = std::max (worst, static_cast<double> (std::abs (alone[i] - whole[i])));
        peak = std::max (peak, static_cast<double> (std::abs (whole[i])));
    }
    activations (false);
    const auto shared = render (-2.0, true);
    const double atMainDb = 10.0 * std::log10 (power (atMain) / power (whole) + 1e-30), sharedRatio = power (shared) / power (whole);
    std::printf ("  transient groups: a layer reading its own attacks within %.1e of the whole part (peak %.2f); in the other half %.0f dB; "
                 "sharing them evenly, %.3f of their power\n", worst, peak, atMainDb, sharedRatio);
    CHECK (peak > 0.1 && worst < 1e-3 * peak && atMainDb < -60.0 && std::abs (sharedRatio - 0.5) < 0.01);
}

std::uint64_t fingerprint (const std::vector<float>& x)
{
    std::uint64_t h = 1469598103934665603ull;  // FNV-1a over the samples' bits
    for (float v : x)
    {
        std::uint32_t bits;
        std::memcpy (&bits, &v, sizeof bits);
        h = (h ^ bits) * 1099511628211ull;
    }
    return h;
}

// Stage 3 adds its features behind settings (per-layer playheads, ...): with all of them at
// their defaults, the instrument's output stays bit for bit what it was before stage 3, at
// every grain shape and with the transient part. The fingerprints were taken before (the AVX2
// and the portable builds round differently), with MSVC on x64: only that build is held to
// them. Another compiler or processor rounds its own way (fused multiply-adds, its own sin and
// exp), so there the check is that the same phrase twice gives the same bits; what it sounds
// like is the golden rows' and the other tests' matter.
void testDefaultsUnchanged()
{
    const int sr = 48000;
    std::vector<float> l, r;
    hitsSignal (sr, 6.0, l, r);
    const float* in[2] = { l.data(), r.data() };
    gss::AssetBuildOptions options = engineOptions();
    options.splitTransients = true;
    const gss::SlotAsset asset = gss::buildSlotAsset (in, 2, static_cast<int> (l.size()), sr, gss::Key { 9, gss::Mode::major }, options);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    const std::vector<PhraseNote> notes { { 60, 0, 0.05, 0.6 }, { 62, 2, 0.5, 0.5 }, { 64, -3, 1.1, 0.4 } };
    struct Case
    {
        float shape;
        double speed, spray;
    };
    const Case cases[] { { 0.0f, 1.0, 0.15 }, { 0.3f, 1.0, 0.15 }, { 0.5f, 1.0, 0.15 }, { 0.8f, 1.0, 0.15 }, { 1.0f, 1.0, 0.15 }, { 0.3f, 0.75, 0.05 } };
    const auto printOf = [&] (const Case& c) {
        gss::InstrumentSettings settings;
        settings.grains.shape = c.shape;
        settings.grains.startSec = 1.5;
        settings.grains.speed = c.speed;
        settings.grains.spraySec = c.spray;
        gss::Instrument instrument;
        instrument.prepare (asset, layouts, nullptr);
        instrument.setSettings (settings);
        instrument.setOffline (true);
        return fingerprint (playPhrase (instrument, notes, sr, 2.0, 256));
    };
    std::uint64_t prints[std::size (cases)] {};
    for (std::size_t c = 0; c < std::size (cases); ++c)
        prints[c] = printOf (cases[c]);
    std::printf ("  defaults: fingerprints");
    for (std::uint64_t p : prints)
        std::printf (" %016llx", static_cast<unsigned long long> (p));
    std::printf ("\n");
    // Shapes 0.5, 0.8 and 1 changed on purpose once (2026-11-04): the tiles read half their
    // window ahead, so they sound with the grains (they came 85 ms late before).
#if defined(_MSC_VER) && ! defined(__clang__) && defined(_M_X64)
   #if GSS_HAVE_AVX2
    const std::uint64_t before[] { 0x6256de8058575b8cull, 0xcd27dab1c0de01d3ull, 0x03aaf4cd81c405adull,
                                   0xbe791396ebced030ull, 0x1e4a2b48574c4465ull, 0xd90089595008a699ull };
   #else
    const std::uint64_t before[] { 0x77bff8154656eaebull, 0x7b6bde8536536c00ull, 0x405b2c05a2e3e64bull,
                                   0x1a9902689397b608ull, 0xf465b167f6b9cd4dull, 0x096a810dbabc2366ull };
   #endif
    for (std::size_t c = 0; c < std::size (cases); ++c)
        CHECK (prints[c] == before[c]);
#else
    for (std::size_t c = 0; c < std::size (cases); ++c)
        CHECK (printOf (cases[c]) == prints[c]);
#endif
}

// The RMS of a sample's sounding parts (load-time level alignment, PRODUCT_SPEC §18.6): a tone and
// noise of known RMS read back exactly; silence in between does not pull it down; 6 dB quieter
// reads 6 dB lower; silence is -200.
void testSoundingRms()
{
    const int sr = 48000;
    const auto rmsOf = [sr] (const std::vector<float>& l, const std::vector<float>& r) {
        const float* ch[2] = { l.data(), r.data() };
        return gss::soundingRmsDb (ch, 2, static_cast<int> (l.size()), sr);
    };
    const auto tone = sine (452.0, sr, 4 * sr, 0.3f);  // RMS 0.3 / sqrt 2: -13.47 dBFS
    std::vector<float> gappy = tone;
    std::fill (gappy.begin() + sr, gappy.begin() + 3 * sr, 0.0f);  // half of it silent
    const auto half = sine (452.0, sr, 4 * sr, 0.15f);
    std::uint32_t seed = 99u;
    std::vector<float> noise (static_cast<std::size_t> (4 * sr));
    double power = 0.0;
    for (auto& v : noise)
    {
        seed = seed * 1664525u + 1013904223u;
        v = 0.1f * (static_cast<float> (seed >> 8) / 8388608.0f - 1.0f);
        power += static_cast<double> (v) * v;
    }
    const double noiseTrue = 10.0 * std::log10 (power / static_cast<double> (noise.size()));
    const double toneDb = rmsOf (tone, tone), gappyDb = rmsOf (gappy, gappy), halfDb = rmsOf (half, half), noiseDb = rmsOf (noise, noise);
    std::printf ("  sounding RMS: tone %.2f dBFS (true -13.47), with half of it silent %.2f, half as loud %.2f, noise %.2f (true %.2f)\n", toneDb, gappyDb,
                 halfDb, noiseDb, noiseTrue);
    CHECK (std::abs (toneDb + 13.47) < 0.05);
    CHECK (std::abs (gappyDb - toneDb) < 0.2);
    CHECK (std::abs ((toneDb - halfDb) - 6.02) < 0.05);
    CHECK (std::abs (noiseDb - noiseTrue) < 0.05);
    const std::vector<float> silent (static_cast<std::size_t> (sr), 0.0f);
    CHECK (rmsOf (silent, silent) == -200.0);
}

// The look-ahead brickwall limiter (PRODUCT_SPEC §18.6): never over the ceiling without its last
// clamp having to act (overshoots 0: the delay and the windows line up), the input exactly
// (delayed) below it, the same delay on or off, smooth, the channels linked, back up after a
// peak, block size free; at full capacity, right after a reset, across a change of length; not
// finite in, finite out.
void testBrickwallLimiter()
{
    const double rate = 48000.0;
    const float ceiling = std::pow (10.0f, -1.0f / 20.0f);
    const int n = static_cast<int> (rate * 3.0);
    std::uint32_t seed = 12345u;
    const auto noise = [&seed] {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<float> (seed >> 8) / 8388608.0f - 1.0f;
    };
    std::vector<float> quiet (static_cast<std::size_t> (n)), spiky (static_cast<std::size_t> (n));
    for (int i = 0; i < n; ++i)
    {
        quiet[static_cast<std::size_t> (i)] = 0.5f * noise();
        // noise at -12 dBFS with decaying bursts up to +18 dBFS every 0.25 s (they fill the deque),
        // single-sample spikes between, and one 10 samples in (before a look-ahead's worth of past)
        const int b = i % 12000;
        const float burst = b < 400 ? 8.0f * std::exp (-static_cast<float> (b) / 120.0f) : 0.0f;
        const float spike = (i % 7001) == 3500 || i == 10 ? 5.0f : 0.0f;
        spiky[static_cast<std::size_t> (i)] = 0.25f * noise() * (1.0f + burst) + spike;
    }
    struct Out
    {
        std::vector<float> left, right;
        std::int64_t overshoots = 0;
    };
    const auto run = [&] (const std::vector<float>& in, int capacity, int length, bool active, int blockSize, int switchTo = 0) {
        gss::dsp::BrickwallLimiter lim;
        lim.prepare (capacity);
        lim.setLength (length);
        lim.setCeiling (ceiling);
        lim.setRelease (0.08, rate);
        Out o { in, in, 0 };
        for (std::size_t i = 0; i < o.right.size(); ++i)
            o.right[i] *= -0.5f;  // (a quieter right channel: the two are linked)
        for (int at = 0; at < n; at += blockSize)
        {
            if (switchTo > 0 && at >= n / 2)
            {
                o.overshoots += lim.overshoots();  // (setLength resets the count)
                lim.setLength (switchTo);
                switchTo = 0;
            }
            lim.process (o.left.data() + at, o.right.data() + at, std::min (blockSize, n - at), active);
        }
        o.overshoots += lim.overshoots();
        return o;
    };
    struct Case
    {
        int capacity, length;
    };
    for (const Case c : { Case { 128, 1 }, Case { 128, 24 }, Case { 128, 72 }, Case { 72, 72 } })
    {
        const int delay = c.length - 1;
        // Below the ceiling: the input, delayed, exactly.
        const Out q = run (quiet, c.capacity, c.length, true, 256);
        bool exact = true;
        for (int i = delay; i < n; ++i)
            exact = exact && q.left[static_cast<std::size_t> (i)] == quiet[static_cast<std::size_t> (i - delay)];
        CHECK (exact && q.overshoots == 0);
        // Over it: never past the ceiling and the clamp never needed, the gain smooth (a step at
        // most 1 / length a sample), the right channel at the left's gain.
        const Out o = run (spiky, c.capacity, c.length, true, 256);
        float top = 0.0f, worstStep = 0.0f, least = 1.0f, worstLink = 0.0f;
        float lastGain = -1.0f;
        for (int i = delay; i < n; ++i)
        {
            const float in = spiky[static_cast<std::size_t> (i - delay)], out = o.left[static_cast<std::size_t> (i)];
            top = std::max ({ top, std::abs (out), std::abs (o.right[static_cast<std::size_t> (i)]) });
            if (std::abs (in) > 1.0e-2f)
            {
                const float gain = out / in, gainRight = o.right[static_cast<std::size_t> (i)] / (-0.5f * in);
                worstLink = std::max (worstLink, std::abs (gain - gainRight));
                if (c.length > 1 && lastGain >= 0.0f && i > 4800)
                    worstStep = std::max (worstStep, lastGain - gain);
                least = std::min (least, gain);
                lastGain = gain;
            }
            else
                lastGain = -1.0f;  // (a gain step is only measured between neighbouring samples)
        }
        CHECK (top <= ceiling + 1.0e-6f && o.overshoots == 0);
        CHECK (least < 0.2f);  // (it did limit: the bursts reach +18 dBFS)
        CHECK (worstLink < 1.0e-4f);
        if (c.length > 1)
            CHECK (worstStep <= 1.0f / static_cast<float> (c.length) + 0.02f);
        // Off: the input, delayed, exactly (the same delay as on).
        const Out off = run (spiky, c.capacity, c.length, false, 256);
        bool passes = true;
        for (int i = delay; i < n; ++i)
            passes = passes && off.left[static_cast<std::size_t> (i)] == spiky[static_cast<std::size_t> (i - delay)];
        CHECK (passes);
        // The block size changes nothing.
        const Out b1 = run (spiky, c.capacity, c.length, true, 1), b7 = run (spiky, c.capacity, c.length, true, 333);
        CHECK (b1.left == o.left && b7.left == o.left && b1.right == o.right && b7.right == o.right);
        std::printf ("  limiter, room %3d, look-ahead %2d: peak %.4f (ceiling %.4f), clamp needed %lld times, least gain %.3f, worst gain step %.4f a sample\n",
                     c.capacity, c.length, top, ceiling, static_cast<long long> (o.overshoots), least, worstStep);
    }
    // A change of length mid-stream (as Low latency): still never over, the clamp never needed.
    {
        const Out o = run (spiky, 128, 72, true, 256, 24);
        float top = 0.0f;
        for (std::size_t i = 0; i < o.left.size(); ++i)
            top = std::max ({ top, std::abs (o.left[i]), std::abs (o.right[i]) });
        CHECK (top <= ceiling + 1.0e-6f && o.overshoots == 0);
    }
    // After a lone peak the gain comes back: 0.4 s later (5 release times) it is all but 1.
    {
        std::vector<float> in (static_cast<std::size_t> (n), 0.3f);
        in[static_cast<std::size_t> (rate)] = 4.0f;
        const Out o = run (in, 128, 72, true, 256);
        const auto at = [&o] (double s) { return o.left[static_cast<std::size_t> (s * 48000.0) + 71] / 0.3f; };
        CHECK (at (0.5) == 1.0f);           // before the look-ahead reaches it: untouched
        CHECK (at (1.0 + 0.4) > 0.99f);     // back up
        CHECK (at (1.0 + 0.01) < 0.95f);    // (still on its way)
    }
    // Not finite in: 0 in its place, nothing but finite numbers out.
    {
        std::vector<float> in = spiky;
        in[1000] = std::numeric_limits<float>::quiet_NaN();
        in[2000] = std::numeric_limits<float>::infinity();
        in[3000] = -std::numeric_limits<float>::infinity();
        for (const bool active : { true, false })
        {
            const Out o = run (in, 128, 72, active, 256);
            bool finite = true;
            for (std::size_t i = 0; i < o.left.size(); ++i)
                finite = finite && std::isfinite (o.left[i]) && std::isfinite (o.right[i]);
            CHECK (finite && o.left[1071] == 0.0f);
        }
    }
    gss::dsp::BrickwallLimiter lim;
    lim.prepare (100);
    lim.setLength (72);
    CHECK (lim.latency() == 71);
    lim.setLength (500);
    CHECK (lim.getLength() == 100 && lim.latency() == 99);
}

// Stage 5a placement (Placement.h, ARCHITECTURE §12.4). The grain engine: a centred cloud set
// explicitly renders exactly as none; hard left leaves the right channel silent; the far end is
// heard 25 ms late, at the matrix's level, through the dark path's low-pass (its response at
// 8 kHz, also half way); a spreading cloud's grains scatter around its centre, the same whatever
// the block size; clouds picked by weight. The instrument: everything hard left (layers, and the
// attacks following them) leaves the right channel silent at every shape, Classic too; attacks in
// a cloud of their own on the other side; far away quieter and darker; a live move takes the
// grains born after it, without a restart.
void testPlacement()
{
    const int sr = 48000;
    struct Told final : gss::ParticleSink
    {
        std::vector<gss::Particle> got;
        void add (const gss::Particle& p) noexcept override
        {
            if (got.size() < got.capacity())
                got.push_back (p);
        }
    };
    // Two sources: a 100 Hz and an 8 kHz pair, sine on the left and cosine on the right (equal
    // power, uncorrelated over whole periods).
    const std::size_t n = std::size_t { 1 } << 18;
    std::vector<float> lowL (n), lowR (n), highL (n), highR (n);
    for (std::size_t i = 0; i < n; ++i)
    {
        const double t = static_cast<double> (i) / sr;
        lowL[i] = static_cast<float> (0.5 * std::sin (6.283185307179586 * 100.0 * t));
        lowR[i] = static_cast<float> (0.5 * std::cos (6.283185307179586 * 100.0 * t));
        highL[i] = static_cast<float> (0.5 * std::sin (6.283185307179586 * 8000.0 * t));
        highR[i] = static_cast<float> (0.5 * std::cos (6.283185307179586 * 8000.0 * t));
    }
    const auto sourceOf = [n] (const std::vector<float>& a, const std::vector<float>& b) {
        gss::GrainSource s;
        s.ring[0] = a.data();
        s.ring[1] = b.data();
        s.mask = n - 1;
        s.validFrom = 0;
        s.readyEnd = static_cast<std::int64_t> (n);
        return s;
    };
    const gss::GrainSource low = sourceOf (lowL, lowR), high = sourceOf (highL, highR);
    struct Out
    {
        std::vector<float> l, r;
        std::vector<gss::Particle> told;
        int displaced = 0;
    };
    const int total = 3 * sr;
    const auto render = [&] (const gss::GrainSource& src, const gss::GrainSettings& s, const std::function<void (gss::GrainEngine&)>& place,
                             int block) {
        gss::GrainEngine e;
        e.prepare (sr, 1);
        Told sink;
        sink.got.reserve (200000);
        e.setParticleSink (&sink);
        e.start (s, 77, 1);
        if (place)
            place (e);
        Out o;
        o.l.assign (static_cast<std::size_t> (total), 0.0f);
        o.r.assign (o.l.size(), 0.0f);
        for (int at = 0; at < total; at += block)
            e.render (&src, o.l.data() + at, o.r.data() + at, std::min (block, total - at));
        o.told = sink.got;
        o.displaced = e.displacedGrains();
        return o;
    };
    const auto power = [sr] (const std::vector<float>& x, double from, double to) {
        double sum = 0.0;
        const auto a = static_cast<std::size_t> (from * sr), b = static_cast<std::size_t> (to * sr);
        for (std::size_t i = a; i < b; ++i)
            sum += static_cast<double> (x[i]) * x[i];
        return sum / static_cast<double> (b - a);
    };
    const auto db = [] (double ratio) { return 10.0 * std::log10 (std::max (ratio, 1e-30)); };
    gss::GrainSettings dense;
    dense.startSec = 1.0;
    dense.speed = 0.5;
    gss::GrainSettings sparse = dense;
    sparse.overlap = 0.05f;
    sparse.lengthJitter = 0.0f;
    sparse.preroll = false;

    // A centred cloud, set or picked, is no placement at all.
    {
        const Out none = render (low, dense, nullptr, 256);
        const Out set = render (low, dense, [] (gss::GrainEngine& e) { e.setPlace (0, gss::GrainPlace {}); }, 256);
        const Out picked = render (low, dense, [] (gss::GrainEngine& e) {
            const gss::GrainPlace two[2] {};
            const float w[2] { 1.0f, 3.0f };
            e.setPlaces (two, w, 2);
        }, 256);
        CHECK (set.l == none.l && set.r == none.r && picked.l == none.l && picked.r == none.r);
    }
    // Hard left: nothing on the right.
    {
        const Out left = render (low, dense, [] (gss::GrainEngine& e) { e.setPlace (0, { -1.0f, 0.0f, 0.0f }); }, 256);
        double peakR = 0.0, peakL = 0.0;
        for (std::size_t i = 0; i < left.l.size(); ++i)
        {
            peakL = std::max (peakL, std::abs (static_cast<double> (left.l[i])));
            peakR = std::max (peakR, std::abs (static_cast<double> (left.r[i])));
        }
        std::printf ("  placement, hard left: left peak %.3f, right peak %g\n", peakL, peakR);
        CHECK (peakL > 0.1 && peakR == 0.0);
    }
    // The far end: 25 ms late.
    {
        const Out near = render (low, sparse, nullptr, 256);
        const Out far = render (low, sparse, [] (gss::GrainEngine& e) { e.setPlace (0, { 0.0f, 1.0f, 0.0f }); }, 256);
        const auto firstOf = [] (const std::vector<float>& x) {
            std::size_t i = 0;
            while (i < x.size() && x[i] == 0.0f)
                ++i;
            return i;
        };
        const std::size_t a = firstOf (near.l), b = firstOf (far.l);
        std::printf ("  placement, far: first sample %zu, near %zu (%zu later; %.0f expected)\n", b, a, b - a, 0.025 * sr);
        CHECK (a < near.l.size() && b == a + static_cast<std::size_t> (std::lround (0.025 * sr)));
        // A spreading cloud's grains all come by its centre's depth (alike reads stay together);
        // clouds picked by weight, by their mean depth.
        const Out spread = render (low, sparse, [] (gss::GrainEngine& e) { e.setPlace (0, { 0.0f, 0.5f, 0.8f }); }, 256);
        const Out picked = render (low, sparse, [] (gss::GrainEngine& e) {
            const gss::GrainPlace two[2] { { -0.5f, 0.0f, 0.0f }, { 0.5f, 1.0f, 0.0f } };
            const float w[2] { 3.0f, 1.0f };
            e.setPlaces (two, w, 2);
        }, 256);
        const std::size_t c = firstOf (spread.l), d = firstOf (picked.l);
        std::printf ("  placement, spread around half way: %zu later; two clouds near and far, 3 : 1: %zu later\n", c - a, d - a);
        CHECK (c == a + static_cast<std::size_t> (std::lround (0.0125 * sr)) && d == a + static_cast<std::size_t> (std::lround (0.00625 * sr)));
    }
    // Its level (the matrix, with the low tone through the dark path unchanged) and its darkness.
    {
        const gss::placement::Mix far = gss::placement::mixAt (0.0f, 1.0f), mid = gss::placement::mixAt (0.0f, 0.5f);
        const auto expected = [] (const gss::placement::Mix& m) { return (m.ll * m.ll + m.lr * m.lr + m.rl * m.rl + m.rr * m.rr) / 2.0; };
        const auto ratio = [&] (const gss::GrainSource& src, float z) {
            const Out at = render (src, dense, [z] (gss::GrainEngine& e) { e.setPlace (0, { 0.0f, z, 0.0f }); }, 256);
            const Out centre = render (src, dense, nullptr, 256);
            return (power (at.l, 0.5, 2.9) + power (at.r, 0.5, 2.9)) / (power (centre.l, 0.5, 2.9) + power (centre.r, 0.5, 2.9));
        };
        const double lowFar = db (ratio (low, 1.0f)), lowMid = db (ratio (low, 0.5f));
        const double highFar = db (ratio (high, 1.0f)), highMid = db (ratio (high, 0.5f));
        const std::complex<double> h = gss::placement::darkResponse (8000.0, sr);
        const double darkFar = 20.0 * std::log10 (std::abs (h)), darkMid = 20.0 * std::log10 (std::abs (1.0 - static_cast<double> (mid.dark) + static_cast<double> (mid.dark) * h));
        std::printf ("  placement, level: far %.2f dB (matrix %.2f), half way %.2f dB (matrix %.2f); 8 kHz further down by %.2f dB far (filter %.2f),"
                     " %.2f half way (%.2f)\n",
                     lowFar, db (expected (far)), lowMid, db (expected (mid)), highFar - lowFar, darkFar, highMid - lowMid, darkMid);
        CHECK (std::abs (lowFar - db (expected (far))) < 0.3 && std::abs (lowMid - db (expected (mid))) < 0.3);
        CHECK (std::abs ((highFar - lowFar) - darkFar) < 1.5 && std::abs ((highMid - lowMid) - darkMid) < 1.0);
        CHECK (lowFar < -7.0 && lowFar > -11.0);
    }
    // A spreading cloud: grains scattered around its centre (within the room), the same whatever
    // the block size (to the rounding of the eight-wide and per-sample code, which the block
    // edges share out differently), none moved for want of source.
    {
        const auto place = [] (gss::GrainEngine& e) { e.setPlace (0, { 0.2f, 0.3f, 0.6f }); };
        const Out a = render (low, dense, place, 256), b = render (low, dense, place, 37), c = render (low, dense, place, 4096);
        double meanX = 0.0, meanZ = 0.0, spreadX = 0.0;
        bool inside = true;
        for (const auto& p : a.told)
        {
            meanX += p.x;
            meanZ += p.z;
            inside = inside && p.x >= -1.0f && p.x <= 1.0f && p.z >= 0.0f && p.z <= 1.0f;
        }
        meanX /= static_cast<double> (a.told.size());
        meanZ /= static_cast<double> (a.told.size());
        for (const auto& p : a.told)
            spreadX += (p.x - meanX) * (p.x - meanX);
        spreadX = std::sqrt (spreadX / static_cast<double> (a.told.size()));
        double apart = 0.0;
        for (std::size_t i = 0; i < a.l.size(); ++i)
            apart = std::max ({ apart, std::abs (static_cast<double> (a.l[i]) - b.l[i]), std::abs (static_cast<double> (a.r[i]) - b.r[i]),
                                std::abs (static_cast<double> (a.l[i]) - c.l[i]), std::abs (static_cast<double> (a.r[i]) - c.r[i]) });
        std::printf ("  placement, spread 0.6 around (0.2, 0.3): %zu grains, mean (%.3f, %.3f), x spread %.3f; blocks 37, 4096: within %g\n",
                     a.told.size(), meanX, meanZ, spreadX, apart);
        CHECK (a.told.size() > 150 && inside && std::abs (meanX - 0.2) < 0.06 && std::abs (meanZ - 0.3) < 0.05 && spreadX > 0.15);
        CHECK (apart < 1e-5 && a.told.size() == b.told.size() && a.displaced == 0);
    }
    // Clouds picked by weight.
    {
        const Out picked = render (low, dense, [] (gss::GrainEngine& e) {
            const gss::GrainPlace two[2] { { -1.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f } };
            const float w[2] { 3.0f, 1.0f };
            e.setPlaces (two, w, 2);
        }, 256);
        int lefts = 0;
        for (const auto& p : picked.told)
            lefts += p.x < 0.0f ? 1 : 0;
        const double share = static_cast<double> (lefts) / static_cast<double> (picked.told.size());
        std::printf ("  placement, two clouds 3 : 1: %.3f of %zu grains in the first\n", share, picked.told.size());
        CHECK (std::abs (share - 0.75) < 0.04);
    }

    // The instrument.
    std::vector<float> l, r;
    hitsSignal (sr, 6.0, l, r);
    const float* in[2] = { l.data(), r.data() };
    gss::AssetBuildOptions options = engineOptions();
    options.splitTransients = true;
    const gss::SlotAsset asset = gss::buildSlotAsset (in, 2, static_cast<int> (l.size()), sr, gss::Key { 9, gss::Mode::major }, options);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    const std::vector<PhraseNote> notes { { 60, 0, 0.05, 0.6 }, { 62, 2, 0.75, 0.6 } };
    const auto play = [&] (const gss::InstrumentSettings& s, bool classic = false) {
        gss::Instrument instrument;
        instrument.prepare (asset, nullptr, layouts, nullptr, 256, 0, classic);
        instrument.setSettings (s);
        instrument.setOffline (true);
        return playPhrase (instrument, notes, sr, 1.8, 256);
    };
    const auto halves = [] (const std::vector<float>& x, double& left, double& right) {
        left = right = 0.0;
        const std::size_t h = x.size() / 2;
        for (std::size_t i = 0; i < h; ++i)
        {
            left = std::max (left, std::abs (static_cast<double> (x[i])));
            right = std::max (right, std::abs (static_cast<double> (x[h + i])));
        }
    };
    for (const float shape : { 0.3f, 0.5f, 0.8f })
        for (const bool classic : { false, true })
        {
            gss::InstrumentSettings s;
            s.grains.shape = shape;
            s.grains.startSec = 1.5;
            s.layerMode = classic ? gss::LayerMode::classic : gss::LayerMode::modern;
            for (auto& p : s.places)
                p = { -1.0f, 0.4f, 0.0f };
            s.wholePlace = { -1.0f, 0.4f, 0.0f };
            double peakL = 0.0, peakR = 0.0;
            halves (play (s, classic), peakL, peakR);
            // The attacks in a cloud of their own on the right.
            s.attackOwnPlace = true;
            s.attackPlace = { 1.0f, 0.0f, 0.2f };
            double ownL = 0.0, ownR = 0.0;
            halves (play (s, classic), ownL, ownR);
            std::printf ("  placement, shape %.1f%s hard left: peaks %.3f / %g; attacks on the right: %.3f / %.3f\n", shape,
                         classic ? " Classic" : "", peakL, peakR, ownL, ownR);
            CHECK (peakL > 0.02 && peakR == 0.0 && ownR > 0.01);
        }
    // Far away: quieter, and darker (more so above 4 kHz than below 1 kHz).
    {
        gss::InstrumentSettings s;
        s.grains.shape = 0.3f;
        s.grains.startSec = 1.5;
        const std::vector<float> near = play (s);
        for (auto& p : s.places)
            p = { 0.0f, 1.0f, 0.0f };
        const std::vector<float> far = play (s);
        const auto split = [] (const std::vector<float>& x) { return std::vector<float> (x.begin(), x.begin() + static_cast<std::ptrdiff_t> (x.size() / 2)); };
        double totalNear = 0.0, totalFar = 0.0;
        const double lowNear = bandEnergy (split (near), sr, 50.0, 1000.0, totalNear), lowFar = bandEnergy (split (far), sr, 50.0, 1000.0, totalFar);
        const double highNear = bandEnergy (split (near), sr, 4000.0, 16000.0, totalNear), highFar = bandEnergy (split (far), sr, 4000.0, 16000.0, totalFar);
        std::printf ("  placement, far away: %.1f dB overall, below 1 kHz %.1f dB, 4..16 kHz %.1f dB\n", db (totalFar / totalNear),
                     db (lowFar / lowNear), db (highFar / highNear));
        CHECK (db (totalFar / totalNear) < -7.0 && db (highFar / highNear) < db (lowFar / lowNear) - 8.0);
    }
    // A live move: the grains born after it are on the left; no restart.
    {
        gss::InstrumentSettings s;
        s.grains.shape = 0.3f;
        s.grains.startSec = 1.5;
        gss::Instrument instrument;
        instrument.prepare (asset, nullptr, layouts, nullptr, 256, 0, false);
        instrument.setSettings (s);
        instrument.setOffline (true);
        const int length = static_cast<int> (1.6 * sr), block = 256;
        std::vector<float> outL (static_cast<std::size_t> (length), 0.0f), outR (outL.size(), 0.0f);
        for (int at = 0; at < length; at += block)
        {
            if (at == 0)
                instrument.noteOn (60, 0, 1.0f, 0);
            if (at <= sr / 2 && at + block > sr / 2)
            {
                for (auto& p : s.places)
                    p = { -1.0f, 0.0f, 0.0f };
                instrument.setSettings (s);
            }
            instrument.render (outL.data() + at, outR.data() + at, std::min (block, length - at));
        }
        double before = 0.0, after = 0.0;
        for (int i = static_cast<int> (0.1 * sr); i < static_cast<int> (0.45 * sr); ++i)
            before = std::max (before, std::abs (static_cast<double> (outR[static_cast<std::size_t> (i)])));
        for (int i = static_cast<int> (0.9 * sr); i < length; ++i)
            after = std::max (after, std::abs (static_cast<double> (outR[static_cast<std::size_t> (i)])));
        std::printf ("  placement, moved hard left while sounding: right peak %.3f before, %g after; restarts %d\n", before, after,
                     instrument.stats().restarts);
        CHECK (before > 0.02 && after == 0.0 && instrument.stats().restarts == 0);
    }
}

// The tracks (2026-11-07, docs/art/tracks.html): each sample through its clip on a shared
// timeline. A moved, stretched or trimmed reads as the same settings in its own seconds would
// (sample for sample); the timeline is as long as the latest clip; where the playhead is over one
// sample only every grain comes from it (the A/B mix makes no difference there), over both the
// mix applies; B following A (the default, old projects) as before.
// Motion (stage 5b, 2026-11-07): swing moves the whole cloud left and right in turn; recede and
// the falling flow make each grain quieter and darker as it sounds; spectral puts a low band
// left and a high one right; orbit moves grains round the centre without changing the level
// much; the spectral tiles swing too; no motion: as before (the defaults' fingerprints).
// Each layer's material (stage 5c, Material.h) through a layer stream: tones of known partials
// in A major, their energies around given frequencies measured on the stream's output.
// - Off: exactly as without it.
// - Stretch: 220 Hz with partials 1..8 at 1 / n; pulled apart at 100 % without the snap, the
//   fifth goes to 220 x 5^1.25 = 1645 Hz and the eighth to 2959; with the snap the fifth lands on
//   G#6 (1661 Hz); pressed together, the eighth goes to 220 x 8^0.75 = 1046; the fundamental stays.
// - Strip: the skeleton at 100 % leaves the sixth partial (-16 dB) at least 20 dB weaker against
//   the fundamental than it was; the shadow at 30 % takes the fundamental down by 6 dB or more and
//   leaves the eighth (-18 dB) as it was.
// - Excite: a 440 Hz sine at 100 % gains its in-key harmonics (E6 1320, A6 1760, A7 3520), not G7
//   (3080 Hz: G is not in A major), and nothing below it.
void testMaterial()
{
    const int sr = 48000;
    const auto toneAsset = [sr] (const std::vector<double>& amplitudes, double hz) {
        const int samples = 4 * sr;
        std::vector<float> x (static_cast<std::size_t> (samples));
        for (int i = 0; i < samples; ++i)
        {
            double v = 0.0;
            for (std::size_t n = 0; n < amplitudes.size(); ++n)
                v += amplitudes[n] * std::sin (6.283185307179586 * hz * static_cast<double> (n + 1) * i / sr + 0.3 * static_cast<double> (n));
            x[static_cast<std::size_t> (i)] = static_cast<float> (0.25 * v);
        }
        const float* channels[2] = { x.data(), x.data() };
        return gss::buildSlotAsset (channels, 2, samples, sr, gss::Key { 9, gss::Mode::major }, engineOptions (1));
    };
    const auto render = [] (const gss::SlotAsset& asset, const gss::LayerMaterial* material, float snap, bool setOff = false) {
        gss::LayerStream stream;
        stream.prepare (asset, 0, 1 << 18);
        gss::LayerStreamSettings settings;
        settings.snapStrength = snap;
        stream.start (settings, 2);
        if (material != nullptr)
            stream.setMaterial (*material);
        else if (setOff)
            stream.setMaterial ({});
        for (int f = 0; f < 80; ++f)
            stream.renderFrame();
        const std::int64_t from = stream.validFrom(), to = stream.readyEnd();
        std::vector<float> l (static_cast<std::size_t> (to - from)), r (l.size());
        stream.read (from, static_cast<int> (l.size()), l.data(), r.data());
        return l;
    };
    const auto near = [sr] (const std::vector<float>& x, double hz) {
        double total = 0.0;
        return 10.0 * std::log10 (bandEnergy (x, sr, hz - 6.0, hz + 6.0, total) + 1.0e-20);
    };
    std::vector<double> harmonic;
    for (int n = 1; n <= 8; ++n)
        harmonic.push_back (1.0 / n);
    const gss::SlotAsset rich = toneAsset (harmonic, 220.0);
    const auto plain = render (rich, nullptr, 1.0f), off = render (rich, nullptr, 1.0f, true);
    gss::LayerMaterial apart;
    apart.stretch = 1.0f;
    gss::LayerMaterial together;
    together.stretch = -1.0f;
    const auto apartFree = render (rich, &apart, 0.0f), apartSnapped = render (rich, &apart, 1.0f), togetherFree = render (rich, &together, 0.0f);
    const auto plainFree = render (rich, nullptr, 0.0f);
    std::printf ("  material: off %s; stretched apart (no snap): fundamental %+.1f dB, 1645 Hz %+.1f (was %+.1f), 2959 %+.1f (was %+.1f), "
                 "1760 %+.1f (was %+.1f)\n",
                 off == plain ? "as without it" : "CHANGED", near (apartFree, 220.0) - near (plainFree, 220.0), near (apartFree, 1645.0) - near (plainFree, 220.0),
                 near (plainFree, 1645.0) - near (plainFree, 220.0), near (apartFree, 2959.0) - near (plainFree, 220.0),
                 near (plainFree, 2959.0) - near (plainFree, 220.0), near (apartFree, 1760.0) - near (plainFree, 220.0), near (plainFree, 1760.0) - near (plainFree, 220.0));
    std::printf ("  material: stretched apart with the snap: 1661 Hz %+.1f, 1645 %+.1f; pressed together: 1046 Hz %+.1f (was %+.1f)\n",
                 near (apartSnapped, 1661.0) - near (plain, 220.0), near (apartSnapped, 1645.0) - near (plain, 220.0),
                 near (togetherFree, 1046.0) - near (plainFree, 220.0), near (plainFree, 1046.0) - near (plainFree, 220.0));
    CHECK (off == plain);
    CHECK (std::abs (near (apartFree, 220.0) - near (plainFree, 220.0)) < 1.5);
    CHECK (near (apartFree, 1645.0) - near (plainFree, 1645.0) > 20.0 && near (apartFree, 2959.0) - near (plainFree, 2959.0) > 20.0
           && near (plainFree, 1760.0) - near (apartFree, 1760.0) > 20.0);
    CHECK (near (apartSnapped, 1661.0) - near (apartSnapped, 1645.0) > 10.0);
    CHECK (near (togetherFree, 1046.0) - near (plainFree, 1046.0) > 20.0);
    // The strip.
    gss::LayerMaterial skeleton;
    skeleton.strip = gss::Strip::skeleton;
    skeleton.stripAmount = 1.0f;
    gss::LayerMaterial shadow;
    shadow.strip = gss::Strip::shadow;
    shadow.stripAmount = 0.3f;
    const auto bones = render (rich, &skeleton, 1.0f), shade = render (rich, &shadow, 1.0f);
    const double sixthBefore = near (plain, 1320.0) - near (plain, 220.0), sixthAfter = near (bones, 1320.0) - near (bones, 220.0);
    std::printf ("  material: skeleton 100 %%: the sixth partial %+.1f dB against the fundamental (was %+.1f); shadow 30 %%: fundamental %+.1f dB, "
                 "eighth %+.1f\n",
                 sixthAfter, sixthBefore, near (shade, 220.0) - near (plain, 220.0), near (shade, 1760.0) - near (plain, 1760.0));
    CHECK (sixthBefore - sixthAfter > 20.0);
    CHECK (near (shade, 220.0) - near (plain, 220.0) < -6.0 && std::abs (near (shade, 1760.0) - near (plain, 1760.0)) < 1.0);
    // The exciter.
    const gss::SlotAsset sine = toneAsset ({ 1.0 }, 440.0);
    gss::LayerMaterial excite;
    excite.excite = 1.0f;
    const auto dry = render (sine, nullptr, 1.0f), lit = render (sine, &excite, 1.0f);
    const double base = near (lit, 440.0);
    double below = 0.0, belowDry = 0.0, total = 0.0;
    below = 10.0 * std::log10 (bandEnergy (lit, sr, 30.0, 400.0, total) + 1.0e-20) - base;
    belowDry = 10.0 * std::log10 (bandEnergy (dry, sr, 30.0, 400.0, total) + 1.0e-20) - near (dry, 440.0);
    std::printf ("  material: excite 100 %% on 440 Hz: E6 %+.1f dB, A6 %+.1f, A7 %+.1f, G7 (out of the key) %+.1f (dry %+.1f); below it %+.1f (dry %+.1f)\n",
                 near (lit, 1320.0) - base, near (lit, 1760.0) - base, near (lit, 3520.0) - base, near (lit, 3080.0) - base,
                 near (dry, 3080.0) - near (dry, 440.0), below, belowDry);
    CHECK (near (lit, 1320.0) - base > -30.0 && near (lit, 1760.0) - base > -30.0 && near (lit, 3520.0) - base > -35.0);
    CHECK (near (lit, 3080.0) - base < near (lit, 3520.0) - base - 25.0);
    CHECK (below < -60.0);  // (nothing below it: the noise floor, as dry)
    // Free (2026-11-08, the user: both): stretched apart and not snapped again, with the snap on:
    // the seventh (snapped to F#6, then 8.4 semitones up) stays at 2407 Hz, out of the key; in key
    // it lands on D7 (2349 Hz).
    gss::LayerMaterial metal = apart;
    metal.stretchInKey = false;
    const auto metalSnapped = render (rich, &metal, 1.0f);
    std::printf ("  material: stretched apart with the snap, the seventh: free 2407 Hz %+.1f, 2349 %+.1f; in key 2349 %+.1f, 2407 %+.1f\n",
                 near (metalSnapped, 2407.0) - near (plain, 220.0), near (metalSnapped, 2349.0) - near (plain, 220.0),
                 near (apartSnapped, 2349.0) - near (plain, 220.0), near (apartSnapped, 2407.0) - near (plain, 220.0));
    CHECK (near (metalSnapped, 2407.0) - near (metalSnapped, 2349.0) > 10.0 && near (apartSnapped, 2349.0) - near (apartSnapped, 2407.0) > 10.0);

    // The same through the tiles (grain shape 1: the tiles alone), the instrument playing A4 (its
    // own pitch) on the same tones.
    const auto tiles = [sr] (const gss::SlotAsset& asset, const gss::LayerMaterial* material, float snap) {
        gss::TimeBandLayoutTable layouts;
        layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
        gss::Instrument inst;
        inst.prepare (asset, layouts, nullptr, 256);
        gss::InstrumentSettings s;
        s.grains.shape = 1.0f;
        s.grains.startSec = 0.5;
        s.grains.speed = 0.4;
        s.snapStrength = snap;
        s.releaseSec = 0.05;
        if (material != nullptr)
            s.materials.fill (*material);
        inst.setSettings (s);
        inst.setOffline (true);
        inst.noteOn (69, 0, 1.0f, 0);
        const int total = static_cast<int> (3.0 * sr);
        std::vector<float> l (static_cast<std::size_t> (total)), r (l.size());
        for (int at = 0; at < total; at += 256)
            inst.render (l.data() + at, r.data() + at, std::min (256, total - at));
        return l;
    };
    const auto tPlainFree = tiles (rich, nullptr, 0.0f), tApartFree = tiles (rich, &apart, 0.0f), tApartSnapped = tiles (rich, &apart, 1.0f);
    const auto tPlain = tiles (rich, nullptr, 1.0f), tBones = tiles (rich, &skeleton, 1.0f);
    const auto tDry = tiles (sine, nullptr, 1.0f), tLit = tiles (sine, &excite, 1.0f);
    const double tBase = near (tLit, 440.0);
    std::printf ("  material, tiles: apart (no snap) 1645 Hz %+.1f dB (was %+.1f), 2959 %+.1f (was %+.1f); with the snap 1661 %+.1f, 1645 %+.1f; "
                 "skeleton: the sixth %+.1f against the fundamental (was %+.1f); excite: E6 %+.1f, A6 %+.1f, G7 %+.1f (dry %+.1f)\n",
                 near (tApartFree, 1645.0) - near (tApartFree, 220.0), near (tPlainFree, 1645.0) - near (tPlainFree, 220.0),
                 near (tApartFree, 2959.0) - near (tApartFree, 220.0), near (tPlainFree, 2959.0) - near (tPlainFree, 220.0),
                 near (tApartSnapped, 1661.0) - near (tApartSnapped, 220.0), near (tApartSnapped, 1645.0) - near (tApartSnapped, 220.0),
                 near (tBones, 1320.0) - near (tBones, 220.0), near (tPlain, 1320.0) - near (tPlain, 220.0), near (tLit, 1320.0) - tBase,
                 near (tLit, 1760.0) - tBase, near (tLit, 3080.0) - tBase, near (tDry, 3080.0) - near (tDry, 440.0));
    CHECK (near (tApartFree, 1645.0) - near (tPlainFree, 1645.0) > 15.0 && near (tApartFree, 2959.0) - near (tPlainFree, 2959.0) > 15.0);
    CHECK (near (tApartSnapped, 1661.0) - near (tApartSnapped, 1645.0) > 6.0);
    CHECK ((near (tPlain, 1320.0) - near (tPlain, 220.0)) - (near (tBones, 1320.0) - near (tBones, 220.0)) > 15.0);
    CHECK (near (tLit, 1320.0) - tBase > -30.0 && near (tLit, 1760.0) - tBase > -30.0 && near (tLit, 3080.0) - tBase < near (tLit, 1760.0) - tBase - 20.0);
}

// Stage 5d, the particle stage (2026-11-08): dispersion, prism, Doppler, on synthetic tones.
void testParticleStage()
{
    const int sr = 48000;
    const auto toneAsset = [sr] (const std::vector<std::pair<double, double>>& partials) {
        const int samples = 4 * sr;
        std::vector<float> x (static_cast<std::size_t> (samples));
        for (int i = 0; i < samples; ++i)
        {
            double v = 0.0;
            for (const auto& [hz, a] : partials)
                v += a * std::sin (6.283185307179586 * hz * i / sr + hz * 0.001);
            x[static_cast<std::size_t> (i)] = static_cast<float> (0.25 * v);
        }
        const float* channels[2] = { x.data(), x.data() };
        return gss::buildSlotAsset (channels, 2, samples, sr, gss::Key { 9, gss::Mode::major }, engineOptions (1));
    };
    // A band's energy in 1024-sample windows (hop 512).
    const auto envelope = [sr] (const std::vector<float>& x, std::size_t from, std::size_t to, double lo, double hi) {
        const int n = 1024;
        gss::dsp::RealFft fft (n);
        std::vector<float> frame (static_cast<std::size_t> (n));
        std::vector<std::complex<float>> spec (static_cast<std::size_t> (fft.numBins()));
        std::vector<double> out;
        for (std::size_t a = from; a + n <= to; a += n / 2)
        {
            for (int i = 0; i < n; ++i)
                frame[static_cast<std::size_t> (i)] = x[a + static_cast<std::size_t> (i)] * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * i / n));
            fft.forward (frame.data(), spec.data());
            double e = 0.0;
            for (std::size_t b = 0; b < spec.size(); ++b)
            {
                const double hz = static_cast<double> (b) * sr / n;
                if (hz >= lo && hz < hi)
                    e += std::norm (spec[b]);
            }
            out.push_back (e);
        }
        return out;
    };
    const auto near = [sr] (const std::vector<float>& x, double hz) {
        double total = 0.0;
        return 10.0 * std::log10 (bandEnergy (x, sr, hz - 40.0, hz + 40.0, total) + 1.0e-20);  // (wide: the grains' envelopes spread a tone)
    };
    const auto rms = [] (const std::vector<float>& x) {
        double s = 0.0;
        for (float v : x)
            s += static_cast<double> (v) * v;
        return 10.0 * std::log10 (s / static_cast<double> (std::max<std::size_t> (1, x.size())) + 1e-30);
    };
    // A note from silence through the instrument: left, right (shape, particles for every layer,
    // the prism copies prepared, the note's seed).
    const auto play = [sr] (const gss::SlotAsset& asset, float shape, const gss::LayerParticle& particles, int prismVoices, double seconds,
                            std::uint64_t noteCount = 0, gss::GrainMotion motion = {}) {
        gss::TimeBandLayoutTable layouts;
        layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
        gss::Instrument inst;
        inst.prepare (asset, nullptr, layouts, nullptr, 256, 0, false, 0, gss::particle::everyLayer (prismVoices));
        gss::InstrumentSettings s;
        s.grains.shape = shape;
        s.grains.startSec = 0.5;
        s.grains.speed = 0.4;
        s.snapStrength = 0.0f;
        s.releaseSec = 0.05;
        s.particles.fill (particles);
        s.motions.fill (motion);
        inst.setSettings (s);
        inst.setOffline (true);
        inst.setNoteCountForTests (noteCount);
        auto x = playPhrase (inst, { { 69, 0, 0.0, seconds } }, sr, seconds, 256);
        const std::size_t half = x.size() / 2;
        return std::make_pair (std::vector<float> (x.begin(), x.begin() + static_cast<std::ptrdiff_t> (half)),
                               std::vector<float> (x.begin() + static_cast<std::ptrdiff_t> (half), x.end()));
    };

    // Dispersion. A late source: silent until its lag, then exactly the source on time, that much
    // later (a moving playhead: it reads where it was then).
    {
        const std::size_t n = std::size_t { 1 } << 18;
        std::vector<float> ring (n);
        std::uint64_t noise = 77;
        for (auto& v : ring)
        {
            noise = noise * 6364136223846793005ull + 1442695040888963407ull;
            v = static_cast<float> (static_cast<double> (noise >> 40) / 16777216.0 - 0.5);
        }
        gss::GrainSource src;
        src.ring[0] = src.ring[1] = ring.data();
        src.mask = n - 1;
        src.validFrom = 0;
        src.readyEnd = static_cast<std::int64_t> (n);
        const auto grainsLate = [&] (double lag) {
            gss::GrainEngine e;
            e.prepare (sr, 1);
            gss::GrainSettings s;
            s.startSec = 1.5;
            s.speed = 1.0;
            s.spraySec = 0.05;
            e.start (s, 5, 1);
            e.setLag (0, lag);
            const int total = 2 * sr;
            std::vector<float> l (static_cast<std::size_t> (total)), r (l.size());
            for (int at = 0; at < total; at += 256)
                e.render (&src, l.data() + at, r.data() + at, std::min (256, total - at));
            return l;
        };
        const auto on = grainsLate (0.0), late = grainsLate (0.2);
        const auto lagSamples = static_cast<std::size_t> (0.2 * sr);
        float before = 0.0f, diff = 0.0f, peak = 0.0f;
        for (std::size_t i = 0; i < lagSamples; ++i)
            before = std::max (before, std::abs (late[i]));
        // (after its entry fade and its pre-roll's grains: the same grains, later)
        for (std::size_t i = lagSamples + static_cast<std::size_t> (0.15 * sr); i < late.size(); ++i)
        {
            diff = std::max (diff, std::abs (late[i] - on[i - lagSamples]));
            peak = std::max (peak, std::abs (on[i - lagSamples]));
        }
        std::printf ("  particle, a source 200 ms late: before it %.1e; after, against the source on time 200 ms later %.1e (peak %.2f)\n",
                     static_cast<double> (before), static_cast<double> (diff), static_cast<double> (peak));
        CHECK (before == 0.0f);
        CHECK (diff < 1e-4f * peak);
    }

    // Each band's lag as the rule gives it (low first: by its place along frequency; random: by its
    // zone's draw for the note), grains (TimeVoice) and tiles alike.
    const gss::SlotAsset lowHigh = toneAsset ({ { 220.0, 1.0 }, { 5000.0, 1.0 } });
    gss::LayerParticle lowFirst, highFirst, random;
    lowFirst.disperseSec = highFirst.disperseSec = random.disperseSec = 0.3f;
    lowFirst.order = gss::DisperseOrder::lowFirst;
    highFirst.order = gss::DisperseOrder::highFirst;
    {
        gss::TimeBandLayoutTable layouts;
        layouts.build (sr, lowHigh.fftSize, gss::timeBandSemitones (0.6f));
        gss::TimeVoice voice;
        voice.prepare (lowHigh, gss::TimeVoice::ringSamplesFor (sr, lowHigh.fftSize, lowHigh.hop, 0.4), &layouts);
        gss::GrainSettings g;
        g.shape = 0.35f;
        double worst = 0.0, lowest = 1.0, highest = 0.0;
        int bands = 0;
        for (const gss::LayerParticle* q : { &lowFirst, &random })
        {
            const gss::NoteParticles note { q, 1, 1234, 0.0 };
            voice.start (g, {}, 1234, nullptr, nullptr, 0, &note);
            const gss::TimeBandLayout* layout = voice.layout();
            bands = layout != nullptr ? static_cast<int> (layout->bands.size()) : 0;
            for (int b = 0; b < bands; ++b)
            {
                const gss::TimeBand& tb = layout->bands[static_cast<std::size_t> (b)];
                const double binHz = static_cast<double> (sr) / lowHigh.fftSize;
                const float along = gss::particle::bandPlace (std::sqrt (std::max (1.0, tb.lo * binHz) * std::max (1.0, tb.hi * binHz)));
                const double want = gss::particle::disperseLag (*q, along, 1234, 0), got = voice.grains().lagSeconds (b);
                worst = std::max (worst, std::abs (want - got));
                if (q == &lowFirst)
                {
                    lowest = std::min (lowest, got);
                    highest = std::max (highest, got);
                }
            }
        }
        gss::TileEngine tiles;
        tiles.prepare (lowHigh, 1);
        gss::TileSettings t;
        t.shape = 1.0f;
        t.numLayers = 1;
        t.particleSeed = 1234;
        double tileWorst = 0.0;
        const double fps = static_cast<double> (sr) / lowHigh.hop;
        for (const gss::LayerParticle* q : { &lowFirst, &highFirst, &random })
        {
            t.particles.fill (*q);
            tiles.start (t, 9);
            for (int b = 0; b < gss::TileEngineTestAccess::numBands (tiles); ++b)
            {
                const double want = gss::particle::disperseLag (*q, gss::TileEngineTestAccess::bandPlace (tiles, b), 1234, 0) * fps;
                tileWorst = std::max (tileWorst, std::abs (want - gss::TileEngineTestAccess::bandLag (tiles, 0, b)));
            }
        }
        std::printf ("  particle, dispersion: %d grain bands late %.0f .. %.0f ms (low first), off the rule by %.1e s; tiles off it by %.2f frames\n",
                     bands, 1000.0 * lowest, 1000.0 * highest, worst, tileWorst);
        CHECK (bands > 2 && worst < 1.0 / sr && tileWorst <= 0.5 && lowest < 0.1 && highest > 0.2);
    }

    // Through the instrument: in the first 120 ms (the note from silence), how much of each band
    // has come, against its steady share: the late one none.
    for (float shape : { 0.35f, 1.0f })
    {
        const auto early = [&] (const std::vector<float>& x, double lo, double hi) {
            const auto e = envelope (x, 0, x.size(), lo, hi);
            const auto steadyFrom = static_cast<std::size_t> (1.0 * sr / 512.0), firstUntil = static_cast<std::size_t> (0.12 * sr / 512.0);
            double steady = 0.0, first = 0.0;
            for (std::size_t i = steadyFrom; i < e.size(); ++i)
                steady += e[i];
            steady /= static_cast<double> (std::max<std::size_t> (1, e.size() - steadyFrom));
            for (std::size_t i = 0; i < firstUntil && i < e.size(); ++i)
                first += e[i];
            return first / std::max (1e-30, steady * static_cast<double> (firstUntil));
        };
        double share[3][2] {};
        int k = 0;
        for (const gss::LayerParticle* q : { &random, &lowFirst, &highFirst })
        {
            const auto [l, r] = play (lowHigh, shape, k == 0 ? gss::LayerParticle {} : *q, 0, 1.6);
            share[k][0] = early (l, 150.0, 300.0);
            share[k][1] = early (l, 3500.0, 7000.0);
            ++k;
        }
        std::printf ("  particle, dispersion (shape %.2f) in the first 120 ms, low / high band against steady: none %.2f / %.2f; low first %.2f / %.2f; "
                     "high first %.2f / %.2f\n",
                     shape, share[0][0], share[0][1], share[1][0], share[1][1], share[2][0], share[2][1]);
        if (shape < 0.6f)
        {
            CHECK (share[0][0] > 0.2 && share[0][1] > 0.2);
            CHECK (share[1][1] < 0.02 && share[2][0] < 0.02);
            CHECK (share[2][1] > 0.1);  // (high first: the high band within it)
        }
        else
            CHECK (share[1][1] < 0.5 * share[0][1] && share[2][0] < 0.5 * share[0][0]);  // (the tiles come in slowly at any rate)
    }

    // Prism: A4 alone; a third and a fifth above (C#5, E5), the first to the left, the second to
    // the right; together as loud as the note alone. Not prepared for: no copies, as without.
    const gss::SlotAsset a4 = toneAsset ({ { 440.0, 1.0 } });
    gss::LayerParticle prism;
    prism.prism = gss::PrismChord::thirdFifth;
    prism.prismWidth = 1.0f;
    prism.prismAmount = 1.0f;
    for (float shape : { 0.3f, 1.0f })
    {
        const auto [dl, dr] = play (a4, shape, {}, 0, 3.0);
        const auto [pl, pr] = play (a4, shape, prism, 2, 3.0);
        const auto [ul, ur] = play (a4, shape, prism, 0, 3.0);
        const double third = 10.0 * std::log10 (std::pow (10.0, near (pl, 554.37) / 10.0) + std::pow (10.0, near (pr, 554.37) / 10.0));
        const double fifth = 10.0 * std::log10 (std::pow (10.0, near (pl, 659.26) / 10.0) + std::pow (10.0, near (pr, 659.26) / 10.0));
        const double root = 10.0 * std::log10 (std::pow (10.0, near (pl, 440.0) / 10.0) + std::pow (10.0, near (pr, 440.0) / 10.0));
        const double level = 10.0 * std::log10 (std::pow (10.0, rms (pl) / 10.0) + std::pow (10.0, rms (pr) / 10.0))
                           - 10.0 * std::log10 (std::pow (10.0, rms (dl) / 10.0) + std::pow (10.0, rms (dr) / 10.0));
        const double rootDry = 10.0 * std::log10 (std::pow (10.0, near (dl, 440.0) / 10.0) + std::pow (10.0, near (dr, 440.0) / 10.0));
        std::printf ("  particle, prism (shape %.2f): C#5 %+.1f dB, E5 %+.1f against A4 (A4 %+.1f against the note alone); C#5 L-R %+.1f dB, "
                     "E5 %+.1f; level %+.1f dB against the note alone; dry C#5 %+.1f; not prepared %s\n",
                     shape, third - root, fifth - root, root - rootDry, near (pl, 554.37) - near (pr, 554.37), near (pl, 659.26) - near (pr, 659.26),
                     level, near (dl, 554.37) - near (dl, 440.0), ul == dl && ur == dr ? "as without" : "with copies (the tiles need none prepared)");
        CHECK (third - root > -12.0 && fifth - root > -12.0);
        CHECK (near (dl, 554.37) - near (dl, 440.0) < -40.0);
        CHECK (near (pl, 554.37) - near (pr, 554.37) > 3.0 && near (pr, 659.26) - near (pl, 659.26) > 3.0);
        CHECK (std::abs (level) < 2.5);
        CHECK (shape >= 0.6f || (ul == dl && ur == dr));
    }

    // (2026-11-23) The prism's Chord: the chord input's notes above the note by semitones (G5 over
    // A4 in A major: out of the key, ten up; then its octave, and the G's an octave up); none
    // held: the key's triad and octave (C#5, E5, A5). The chord as the instrument has it.
    {
        gss::LayerParticle chord = prism;
        chord.prism = gss::PrismChord::chord;
        const auto playChord = [sr, &a4, &chord] (float shape, std::uint16_t held) {
            gss::TimeBandLayoutTable layouts;
            layouts.build (sr, a4.fftSize, gss::timeBandSemitones (0.6f));
            gss::Instrument inst;
            inst.prepare (a4, nullptr, layouts, nullptr, 256, 0, false, 0, gss::particle::everyLayer (3));
            gss::InstrumentSettings s;
            s.grains.shape = shape;
            s.grains.startSec = 0.5;
            s.grains.speed = 0.4;
            s.snapStrength = 0.0f;
            s.releaseSec = 0.05;
            s.particles.fill (chord);
            inst.setSettings (s);
            inst.setChord (held);
            inst.setOffline (true);
            auto x = playPhrase (inst, { { 69, 0, 0.0, 3.0 } }, sr, 3.0, 256);
            const auto chordNow = inst.chordOf (0, held);
            x.resize (x.size() / 2);  // (the left)
            return std::make_pair (x, chordNow);
        };
        // (2026-11-25) The notes themselves: C3 held under A4, copies at C3 (131 Hz) where it is played and its
        // octaves; the pitch class alone puts them all above the note.
        for (float shape : { 0.3f, 1.0f })
        {
            gss::TimeBandLayoutTable layouts;
            layouts.build (sr, a4.fftSize, gss::timeBandSemitones (0.6f));
            gss::Instrument inst;
            inst.prepare (a4, nullptr, layouts, nullptr, 256, 0, false, 0, gss::particle::everyLayer (3));
            gss::InstrumentSettings s;
            s.grains.shape = shape;
            s.grains.startSec = 0.5;
            s.grains.speed = 0.4;
            s.snapStrength = 0.0f;
            s.releaseSec = 0.05;
            s.particles.fill (chord);
            inst.setSettings (s);
            const int c3[] { 48 };
            inst.setChordNotes (c3, 1);
            inst.setOffline (true);
            auto x = playPhrase (inst, { { 69, 0, 0.0, 3.0 } }, sr, 3.0, 256);
            x.resize (x.size() / 2);
            const double low = near (x, 130.81) - near (x, 440.0), folded = near (x, 523.25) - near (x, 440.0);
            const auto copies = inst.prismCopies (69, 0, inst.chordNow());
            std::printf ("  particle, prism on the chord input's notes (shape %.2f): C3 held: C3 %+.1f dB, C5 %+.1f against A4; copies %d %d %d\n", shape, low, folded,
                         copies[0], copies[1], copies[2]);
            CHECK (low > -15.0 && copies[0] == -21 && copies[1] == -9 && copies[2] == 3);  // (one note: it and its octaves up; folded, nothing below A4)
            (void) folded;
        }
        for (float shape : { 0.3f, 1.0f })
        {
            const auto [withChord, heldChord] = playChord (shape, static_cast<std::uint16_t> (1u << 7));  // (G)
            const auto [without, keyChord] = playChord (shape, 0);
            const double up = near (withChord, 783.99) - near (withChord, 440.0), upWithout = near (without, 783.99) - near (without, 440.0);
            const double third = near (without, 554.37) - near (without, 440.0), thirdWith = near (withChord, 554.37) - near (withChord, 440.0);
            std::printf ("  particle, prism on the chord input (shape %.2f): G held: G5 %+.1f dB, C#5 %+.1f against A4; none held: G5 %+.1f, C#5 %+.1f; "
                         "the chords %03x / %03x\n",
                         shape, up, thirdWith, upWithout, third, heldChord, keyChord);
            CHECK (up > -12.0 && upWithout < up - 15.0);
            CHECK (third > -12.0 && thirdWith < third - 10.0);
            CHECK (heldChord == ((1u << 9) | (1u << 7)) && keyChord == ((1u << 9) | (1u << 1) | (1u << 4)));
        }
    }

    // Off is off: particles with only leftovers (no dispersion, no chord) as the defaults; prism
    // copies prepared and not used, the same.
    {
        gss::LayerParticle leftovers;
        leftovers.order = gss::DisperseOrder::highFirst;
        leftovers.prismWidth = 0.9f;
        leftovers.prismAmount = 0.1f;
        const auto [dl, dr] = play (lowHigh, 0.45f, {}, 0, 1.0);
        const auto [ol, orr] = play (lowHigh, 0.45f, leftovers, 0, 1.0);
        const auto [pl, pr] = play (lowHigh, 0.45f, {}, 3, 1.0);
        std::printf ("  particle: off with leftovers %s; copies prepared, none used %s\n", ol == dl && orr == dr ? "as without" : "CHANGED",
                     pl == dl && pr == dr ? "as without" : "CHANGED");
        CHECK (ol == dl && orr == dr);
        CHECK (pl == dl && pr == dr);
    }

    // (2026-11-08 review) The copies no more than were prepared, grains and tiles alike: three asked
    // for, two prepared, plays as the chord of the first two. A restart's voice keeps the note's
    // dispersion (its late bands in already: no dip). Doppler from the note's start: no grain moved.
    {
        gss::LayerParticle three = prism, two = prism;
        three.prism = gss::PrismChord::thirdFifthOctave;
        two.prism = gss::PrismChord::thirdFifth;
        bool same = true;
        for (float shape : { 0.3f, 1.0f })
        {
            const auto [l3, r3] = play (a4, shape, three, 2, 1.5);
            const auto [l2, r2] = play (a4, shape, two, 2, 1.5);
            same = same && l3 == l2 && r3 == r2;
        }
        // A restart (the position moved) 1 s into a note dispersed 300 ms: the level just after
        // against just before.
        gss::TimeBandLayoutTable layouts;
        layouts.build (sr, lowHigh.fftSize, gss::timeBandSemitones (0.6f));
        const auto restartDip = [&] (float shape) {
            gss::Instrument inst;
            inst.prepare (lowHigh, layouts, nullptr, 256);
            gss::InstrumentSettings s;
            s.grains.shape = shape;
            s.grains.startSec = 0.5;
            s.grains.speed = 0.4;
            s.snapStrength = 0.0f;
            gss::LayerParticle q;
            q.disperseSec = 0.3f;
            q.order = gss::DisperseOrder::highFirst;
            s.particles.fill (q);
            inst.setSettings (s);
            inst.setOffline (true);
            const int total = 2 * sr;
            std::vector<float> l (static_cast<std::size_t> (total)), r (l.size());
            inst.noteOn (69, 0, 1.0f, 0);
            for (int at = 0; at < total; at += 256)
            {
                if (at >= sr && s.grains.startSec != 0.7)
                {
                    s.grains.startSec = 0.7;  // (a new position: the note starts again on a new voice)
                    inst.setSettings (s);
                }
                inst.render (l.data() + at, r.data() + at, std::min (256, total - at));
            }
            const auto level = [&] (double from, double to) {
                double e = 0.0;
                for (auto i = static_cast<std::size_t> (from * sr); i < static_cast<std::size_t> (to * sr); ++i)
                    e += static_cast<double> (l[i]) * l[i] + static_cast<double> (r[i]) * r[i];
                return 10.0 * std::log10 (e / ((to - from) * sr) + 1e-30);
            };
            return std::make_pair (level (1.05, 1.35) - level (0.65, 0.95), inst.stats().restarts);
        };
        const auto [dipGrains, restartsGrains] = restartDip (0.35f);
        const auto [dipTiles, restartsTiles] = restartDip (1.0f);
        // Doppler on an orbiting cloud from the note's start.
        gss::GrainMotion orbit;
        orbit.kind = gss::Motion::orbit;
        orbit.amount = 1.0f;
        orbit.doppler = true;
        int displaced = 0;
        {
            gss::Instrument inst;
            inst.prepare (lowHigh, layouts, nullptr, 256);
            gss::InstrumentSettings s;
            s.grains.shape = 0.3f;
            s.grains.startSec = 0.5;
            s.grains.speed = 1.0;
            s.grains.spraySec = 0.4;
            s.motions.fill (orbit);
            inst.setSettings (s);
            inst.setOffline (true);
            playPhrase (inst, { { 69, 0, 0.0, 0.5 }, { 71, 1, 0.6, 0.5 } }, sr, 1.5, 256);
            displaced = inst.stats().displacedGrains;
        }
        std::printf ("  particle: three copies asked, two prepared %s; a restart 1 s into a dispersed note: level %+.1f dB (grains, %d restart), "
                     "%+.1f dB (tiles, %d); Doppler from a note's start, wide spray: %d grains moved\n",
                     same ? "as the chord of two" : "NOT AS TWO", dipGrains, restartsGrains, dipTiles, restartsTiles, displaced);
        CHECK (same);
        CHECK (restartsGrains == 1 && restartsTiles == 1 && dipGrains > -3.0 && dipTiles > -3.0);
        CHECK (displaced == 0);
    }

    // Copies only for the layers with a chord: a prism on one layer of six, prepared for it alone,
    // sounds as prepared for every layer, in a fraction of the memory.
    {
        const gss::SlotAsset six = arpeggioNoiseAsset (sr, 3.0);
        gss::TimeBandLayoutTable sixLayouts;
        sixLayouts.build (sr, six.fftSize, gss::timeBandSemitones (0.6f));
        const auto render = [&] (const gss::PrismCopies& copies, std::size_t& bytes) {
            gss::Instrument inst;
            inst.prepare (six, nullptr, sixLayouts, nullptr, 256, 0, false, 0, copies);
            bytes = inst.bytes();
            gss::InstrumentSettings s;
            s.grains.shape = 0.3f;
            s.grains.startSec = 1.0;
            s.particles[1] = prism;  // (the second layer: a third and a fifth)
            inst.setSettings (s);
            inst.setOffline (true);
            return playPhrase (inst, { { 60, 0, 0.0, 0.8 }, { 64, 2, 0.9, 0.6 } }, sr, 1.8, 256);
        };
        std::size_t none = 0, one = 0, all = 0;
        gss::PrismCopies justOne {};
        justOne[1] = 2;
        render ({}, none);
        const auto x1 = render (justOne, one), xAll = render (gss::particle::everyLayer (2), all);
        std::printf ("  particle: a prism on one layer of %d: copies for it alone %s copies for every layer; the voices %.0f MB (none %.0f, "
                     "every layer %.0f)\n",
                     six.numLayers, x1 == xAll ? "sound as" : "DO NOT SOUND AS", static_cast<double> (one) / 1e6, static_cast<double> (none) / 1e6,
                     static_cast<double> (all) / 1e6);
        CHECK (x1 == xAll);
        CHECK (one > none && one < none + (all - none) / 2);
        // (2026-11-08 review) A chord on one layer only: the note keeps its sub-bands (the idle copies
        // of the others have no layout of their own).
        gss::TimeVoice voice;
        voice.prepare (six, gss::TimeVoice::ringSamplesFor (sr, six.fftSize, six.hop, 0.4), &sixLayouts, false, 0, justOne);
        std::array<gss::LayerParticle, 16> layerParticles {};
        layerParticles[1] = prism;
        const gss::NoteParticles noteParticles { layerParticles.data(), 16, 7, 0.0 };
        gss::GrainSettings banded;
        banded.shape = 0.35f;
        voice.start (banded, {}, 7, nullptr, nullptr, 0, &noteParticles);
        std::printf ("  particle: a chord on one layer, shape 0.35: sub-bands %s\n", voice.layout() != nullptr ? "kept" : "LOST");
        CHECK (voice.layout() != nullptr);
    }

    // Doppler: a 1 kHz tone in grains (120 ms) receding (lower: capped near a semitone, 940 Hz),
    // approaching (higher), orbiting (both ways), against the same motions without it.
    {
        const std::size_t n = std::size_t { 1 } << 18;
        std::vector<float> tone (n);
        for (std::size_t i = 0; i < n; ++i)
            tone[i] = static_cast<float> (0.5 * std::sin (6.283185307179586 * 1000.0 * static_cast<double> (i) / sr));
        gss::GrainSource src;
        src.ring[0] = src.ring[1] = tone.data();
        src.mask = n - 1;
        src.validFrom = 0;
        src.readyEnd = static_cast<std::int64_t> (n);
        const auto grains = [&] (gss::Motion kind, bool doppler, int& displaced) {
            gss::GrainEngine e;
            e.prepare (sr, 1);
            gss::GrainSettings s;
            s.startSec = 0.5;
            s.speed = 0.0;
            s.lengthScale = 4.0;
            e.start (s, 9, 1);
            gss::GrainMotion m;
            m.kind = kind;
            m.amount = 1.0f;
            m.doppler = doppler;
            e.setMotion (0, m, 0.5f);
            const int total = 4 * sr;
            std::vector<float> l (static_cast<std::size_t> (total)), r (l.size());
            for (int at = 0; at < total; at += 256)
                e.render (&src, l.data() + at, r.data() + at, std::min (256, total - at));
            displaced = e.displacedGrains();
            return l;
        };
        // The energy-weighted frequency over 900 .. 1100 Hz, and the share off 1 kHz (+-4 Hz).
        const auto centroid = [sr] (const std::vector<float>& x, double& off) {
            const int n2 = 65536;
            gss::dsp::RealFft fft (n2);
            std::vector<float> frame (static_cast<std::size_t> (n2));
            const std::size_t at = x.size() - static_cast<std::size_t> (n2);
            for (int i = 0; i < n2; ++i)
                frame[static_cast<std::size_t> (i)] = x[at + static_cast<std::size_t> (i)] * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * i / n2));
            std::vector<std::complex<float>> spec (static_cast<std::size_t> (fft.numBins()));
            fft.forward (frame.data(), spec.data());
            double sum = 0.0, weighted = 0.0, far = 0.0;
            for (std::size_t b = 0; b < spec.size(); ++b)
            {
                const double hz = static_cast<double> (b) * sr / n2;
                if (hz < 900.0 || hz > 1100.0)
                    continue;
                const double e = std::norm (spec[b]);
                sum += e;
                weighted += e * hz;
                if (std::abs (hz - 1000.0) > 4.0)
                    far += e;
            }
            off = far / std::max (sum, 1e-30);
            return weighted / std::max (sum, 1e-30);
        };
        int moved = 0, total = 0;
        double offStill = 0.0, offRecede = 0.0, offApproach = 0.0, offOrbit = 0.0, offOrbitPlain = 0.0;
        const double still = centroid (grains (gss::Motion::recede, false, moved), offStill);
        total += moved;
        const double recede = centroid (grains (gss::Motion::recede, true, moved), offRecede);
        total += moved;
        const double approach = centroid (grains (gss::Motion::approach, true, moved), offApproach);
        total += moved;
        centroid (grains (gss::Motion::orbit, false, moved), offOrbitPlain);
        total += moved;
        centroid (grains (gss::Motion::orbit, true, moved), offOrbit);
        total += moved;
        std::printf ("  particle, Doppler on 1 kHz: receding %.1f Hz (without %.1f), approaching %.1f; orbiting %.0f %% of it off 1 kHz "
                     "(without %.0f %%); grains moved %d\n",
                     recede, still, approach, 100.0 * offOrbit, 100.0 * offOrbitPlain, total);
        CHECK (std::abs (still - 1000.0) < 2.0 && recede < 970.0 && recede > 920.0 && approach > 1030.0 && approach < 1080.0);
        CHECK (offOrbit > offOrbitPlain + 0.2);
        CHECK (total == 0);
        (void) offRecede;
        (void) offApproach;
    }
}

// The room's fog (stage 5e): its level against what is sent in (white noise), its tail, its
// predelay, the in-key pull of a tone off the key, idle once quiet.
void testFog()
{
    const int sr = 48000;
    const auto run = [sr] (const std::vector<float>& in, float tail, float inKey, bool* idleAtEnd = nullptr) {
        gss::dsp::Fog fog;
        fog.prepare (sr);
        fog.setSettings (tail, inKey, gss::Key { 9, gss::Mode::major });
        std::vector<float> l (in.size(), 0.0f), r (in.size(), 0.0f);
        for (std::size_t at = 0; at < in.size(); at += 256)
        {
            const int count = static_cast<int> (std::min<std::size_t> (256, in.size() - at));
            fog.process (in.data() + at, in.data() + at, l.data() + at, r.data() + at, count);
        }
        if (idleAtEnd != nullptr)
            *idleAtEnd = fog.idle();
        return l;
    };
    const auto db = [] (const std::vector<float>& x, double from, double to, int rate) {
        double s = 0.0;
        const auto a = static_cast<std::size_t> (from * rate), b = std::min (x.size(), static_cast<std::size_t> (to * rate));
        for (std::size_t i = a; i < b; ++i)
            s += static_cast<double> (x[i]) * x[i];
        return 10.0 * std::log10 (s / static_cast<double> (std::max<std::size_t> (1, b - a)) + 1e-30);
    };
    // White noise for 4 s, then 14 s of silence.
    std::vector<float> noise (static_cast<std::size_t> (18 * sr), 0.0f);
    std::uint64_t z = 99;
    for (std::size_t i = 0; i < static_cast<std::size_t> (4 * sr); ++i)
    {
        z = z * 6364136223846793005ull + 1442695040888963407ull;
        noise[i] = static_cast<float> (static_cast<double> (z >> 40) / 16777216.0 - 0.5) * 0.5f;
    }
    bool idle = false;
    const auto out = run (noise, 0.5f, 0.0f, &idle);
    const double in = db (noise, 1.0, 4.0, sr), steady = db (out, 3.0, 4.0, sr), before = db (out, 0.0, 0.05, sr);
    const double after1 = db (out, 5.0, 5.5, sr), after4 = db (out, 8.0, 8.5, sr);
    const auto longer = run (noise, 1.0f, 0.0f);
    std::printf ("  fog: white noise in, steady fog %+.1f dB against it; in its first 50 ms %+.1f; 1 s after %+.1f, 4 s after %+.1f; tail at 100 %%: "
                 "4 s after %+.1f; idle after %s\n",
                 steady - in, before - in, after1 - in, after4 - in, db (longer, 8.0, 8.5, sr) - in, idle ? "yes" : "NO");
    CHECK (std::abs (steady - in) < 2.0);
    CHECK (before - in < -40.0);
    CHECK (after1 - in < -3.0 && after4 < after1 - 6.0 && db (longer, 8.0, 8.5, sr) > after4 + 6.0);
    CHECK (idle);
    // A tone off the key (1800 Hz in A major: between A6 and A#6) for 1 s: 1 .. 3 s on, the tail at
    // A6 (1760 Hz, its nearest bin) against at 1800 Hz, pulled in or not.
    std::vector<float> tone (static_cast<std::size_t> (6 * sr), 0.0f);
    for (std::size_t i = 0; i < static_cast<std::size_t> (sr); ++i)
        tone[i] = static_cast<float> (0.3 * std::sin (6.283185307179586 * 1800.0 * static_cast<double> (i) / sr));
    const auto lean = [sr] (const std::vector<float>& x) {
        std::vector<float> tailPart (x.begin() + 2 * sr, x.begin() + 4 * sr);
        double total = 0.0;
        return 10.0 * std::log10 ((bandEnergy (tailPart, sr, 1745.0, 1770.0, total) + 1e-30) / (bandEnergy (tailPart, sr, 1790.0, 1810.0, total) + 1e-30));
    };
    const double free = lean (run (tone, 1.0f, 0.0f)), pulled = lean (run (tone, 1.0f, 1.0f));
    std::printf ("  fog: a tone at 1800 Hz (off A major), its tail 1 .. 3 s on, A6 against 1800 Hz: %+.1f dB free, %+.1f dB pulled into the key\n", free, pulled);
    CHECK (pulled > free + 10.0);
}

// Which processors the engine may be started on (2026-11-10; the shell asks before it loads it):
// everything the compiler may use under AVX2 has to be there, and the operating system has to
// save the wide registers. The values are what those processors answer.
void testCpuGate()
{
    using gss::shell::CpuFacts;
    using gss::shell::runsEngine;
    const CpuFacts haswell { 0x7ffafbffu, 0x000027abu, 0x00000021u, 0x7u };      // Core i7-4770 (2013)
    const CpuFacts sandyBridge { 0x1fbae3ffu, 0x00000000u, 0x00000001u, 0x7u };  // Core i7-2600 (2011): AVX, not AVX2
    const CpuFacts core2 { 0x0408e3fdu, 0x00000000u, 0x00000001u, 0x0u };        // Core 2 (2008): neither
    CHECK (runsEngine (haswell));
    CHECK (! runsEngine (sandyBridge));
    CHECK (! runsEngine (core2));
    CHECK (! runsEngine (CpuFacts {}));
    // One thing missing at a time: FMA, POPCNT, OSXSAVE, AVX, F16C; BMI1, AVX2, BMI2; LZCNT.
    for (const int bit : { 12, 23, 27, 28, 29 })
    {
        CpuFacts f = haswell;
        f.leaf1Ecx &= ~(1u << bit);
        CHECK (! runsEngine (f));
    }
    for (const int bit : { 3, 5, 8 })
    {
        CpuFacts f = haswell;
        f.leaf7Ebx &= ~(1u << bit);
        CHECK (! runsEngine (f));
    }
    {
        CpuFacts f = haswell;
        f.extendedEcx &= ~(1u << 5);
        CHECK (! runsEngine (f));
    }
    // The processor has it all, the operating system does not save the wide registers (an old
    // system, a virtual machine set up without them).
    for (const std::uint64_t xcr0 : { std::uint64_t { 0x0 }, std::uint64_t { 0x1 }, std::uint64_t { 0x3 }, std::uint64_t { 0x5 } })
    {
        CpuFacts f = haswell;
        f.xcr0 = xcr0;
        CHECK (! runsEngine (f));
    }
    // More than is needed (AVX-512 and its registers) changes nothing.
    {
        CpuFacts f = haswell;
        f.leaf7Ebx |= 1u << 16;
        f.xcr0 = 0xe7;
        CHECK (runsEngine (f));
    }
   #if defined(_MSC_VER) && defined(_M_X64)
    const CpuFacts here = gss::shell::readCpu();
    std::printf ("  this processor: leaf 1 ECX %08x, leaf 7 EBX %08x, extended ECX %08x, XCR0 %llx: the engine %s\n", here.leaf1Ecx,
                 here.leaf7Ebx, here.extendedEcx, static_cast<unsigned long long> (here.xcr0), runsEngine (here) ? "runs" : "does not run");
   #if defined(__AVX2__)
    CHECK (runsEngine (here));  // (these tests are built for AVX2 themselves, and got this far)
   #endif
   #endif
}

// How long the room rings on after the last grain (what the host is told to keep rendering for):
// the longest of the decays of the objects that are on, as their processors set them.
void testRoomTail()
{
    gss::Room r;
    CHECK (gss::room::tailSeconds (r) == 0.0);
    // The fog: 7 s at the top (its tail at half), a quarter to four times that.
    r.fog = { 0.5f, 0.5f, 0.5f };
    CHECK (std::abs (gss::room::tailSeconds (r) - 7.0) < 1e-9);
    r.fog.tail = 1.0f;
    CHECK (std::abs (gss::room::tailSeconds (r) - 28.0) < 1e-9);
    r.fog.tail = 0.0f;
    CHECK (std::abs (gss::room::tailSeconds (r) - 1.75) < 1e-9);
    // The strings: the lowest (E2) rings longest, 3 s at A3 by (f / 220)^-0.35.
    const double e2 = 3.0 * std::pow (440.0 * std::exp2 ((40 - 69) / 12.0) / 220.0, -0.35);
    r = {};
    r.strings.amount = 0.7f;
    CHECK (std::abs (gss::room::tailSeconds (r) - e2) < 1e-9 && e2 > 4.0 && e2 < 4.5);
    r.strings.decay = 1.0f;
    CHECK (std::abs (gss::room::tailSeconds (r) - e2 * std::sqrt (10.0)) < 1e-9);
    // The longest of them counts (not their sum).
    r.fog = { 0.5f, 0.0f, 0.5f };
    CHECK (std::abs (gss::room::tailSeconds (r) - e2 * std::sqrt (10.0)) < 1e-9);
    // Glass: only frost (its ghost dying) and shatter (its shards thrown later) sound on.
    r = {};
    r.panes[1].density = 0.8f;
    CHECK (gss::room::tailSeconds (r) == 0.0);
    r.panes[1].type = gss::GlassType::frost;
    r.panes[1].tone = 1.0f;  // (its power's time constant 1 s: 60 dB down after 6.9 s)
    CHECK (std::abs (gss::room::tailSeconds (r) - 3.0 * std::log (10.0)) < 1e-9);
    r.panes[1].type = gss::GlassType::shatter;
    CHECK (std::abs (gss::room::tailSeconds (r) - 0.64) < 1e-6);
    // Off: nothing, whatever its other settings say.
    r.panes[1].density = 0.0f;
    r.fog = { 0.0f, 1.0f, 0.5f };
    CHECK (gss::room::tailSeconds (r) == 0.0);
}

// The room's sympathetic strings and coloured glass (stage 5e): white noise sent in; where their
// energy lies (the key's notes, the chord's; a vowel's formants), how long the strings ring, the
// levels.
void testStringsAndGlass()
{
    const int sr = 48000;
    std::vector<float> noise (static_cast<std::size_t> (4 * sr), 0.0f);
    std::uint64_t z = 7;
    for (std::size_t i = 0; i < static_cast<std::size_t> (sr); ++i)
    {
        z = z * 6364136223846793005ull + 1442695040888963407ull;
        noise[i] = static_cast<float> (static_cast<double> (z >> 40) / 16777216.0 - 0.5) * 0.5f;
    }
    const auto band = [sr] (const std::vector<float>& x, double from, double to, double lo, double hi) {
        std::vector<float> part (x.begin() + static_cast<std::ptrdiff_t> (from * sr), x.begin() + static_cast<std::ptrdiff_t> (to * sr));
        double total = 0.0;
        return 10.0 * std::log10 (bandEnergy (part, sr, lo, hi, total) + 1e-30);
    };
    const auto level = [sr] (const std::vector<float>& x, double from, double to) {
        double s = 0.0;
        for (auto i = static_cast<std::size_t> (from * sr); i < static_cast<std::size_t> (to * sr); ++i)
            s += static_cast<double> (x[i]) * x[i];
        return 10.0 * std::log10 (s / ((to - from) * sr) + 1e-30);
    };
    const gss::Key aMajor { 9, gss::Mode::major };
    // The strings: every note of A major, then the chord of A (A, C#, E) alone.
    const auto strings = [&] (const int* chord, int count) {
        gss::dsp::Strings s;
        s.prepare (sr);
        s.setTuning (aMajor, 0.5f, chord, count);
        std::vector<float> l (noise.size(), 0.0f), r (noise.size(), 0.0f);
        for (std::size_t at = 0; at < noise.size(); at += 256)
            s.process (noise.data() + at, noise.data() + at, l.data() + at, r.data() + at, static_cast<int> (std::min<std::size_t> (256, noise.size() - at)));
        return l;
    };
    const auto all = strings (nullptr, 0);
    const int triad[3] { 9, 1, 4 };
    const auto chordOnly = strings (triad, 3);
    // (after the noise: 1.5 .. 2.5 s; A3 220 Hz, A#3 233 Hz out of the key; D4 294 Hz in the key, not the chord; C#4 277 Hz)
    const double inKey = band (all, 1.5, 3.5, 218.0, 222.0) - band (all, 1.5, 3.5, 231.0, 235.0);
    const double chordD = band (chordOnly, 1.5, 3.5, 275.0, 279.0) - band (chordOnly, 1.5, 3.5, 292.0, 296.0);
    std::printf ("  strings: white noise for 1 s: while it sounds %+.1f dB against it; 0.5 s after %+.1f, 2 s after %+.1f; A3 against A#3 (off the key) "
                 "%+.1f dB; tuned to A's chord, C#4 against D4 %+.1f dB\n",
                 level (all, 0.5, 1.0) - level (noise, 0.0, 1.0), level (all, 1.4, 1.6) - level (noise, 0.0, 1.0),
                 level (all, 2.9, 3.1) - level (noise, 0.0, 1.0), inKey, chordD);
    CHECK (std::abs (level (all, 0.5, 1.0) - level (noise, 0.0, 1.0) + 6.0) < 3.0);
    CHECK (level (all, 1.4, 1.6) > level (all, 2.9, 3.1) + 10.0 && level (all, 2.9, 3.1) - level (noise, 0.0, 1.0) > -60.0);
    CHECK (inKey > 15.0 && chordD > 15.0);
    // The glass: the vowel a (its first formant at 800 Hz against 2 kHz between its others), i
    // (2250 Hz against 1150 Hz); the chord of A (C#5 554 Hz against D5 587 Hz); its level.
    std::vector<float> steady (noise.size());  // (noise throughout: 3 s measured)
    for (auto& v : steady)
    {
        z = z * 6364136223846793005ull + 1442695040888963407ull;
        v = static_cast<float> (static_cast<double> (z >> 40) / 16777216.0 - 0.5) * 0.5f;
    }
    const auto glass = [&] (gss::GlassColour c) {
        gss::dsp::Glass g;
        g.prepare (sr);
        g.setColour (c, aMajor, triad, 3);
        std::vector<float> l (steady.size(), 0.0f), r (steady.size(), 0.0f);
        for (std::size_t at = 0; at < steady.size(); at += 256)
            g.process (steady.data() + at, steady.data() + at, l.data() + at, r.data() + at, static_cast<int> (std::min<std::size_t> (256, steady.size() - at)));
        return l;
    };
    const auto a = glass (gss::GlassColour::a), i = glass (gss::GlassColour::i), chord = glass (gss::GlassColour::chord);
    const double aShape = band (a, 0.5, 3.5, 780.0, 820.0) - band (a, 0.5, 3.5, 1980.0, 2020.0);
    const double iShape = band (i, 0.5, 3.5, 2230.0, 2270.0) - band (i, 0.5, 3.5, 1130.0, 1170.0);
    const double chordShape = band (chord, 0.5, 3.5, 550.0, 558.0) - band (chord, 0.5, 3.5, 583.0, 591.0);
    std::printf ("  glass: a %+.1f dB at 800 Hz against 2 kHz, level %+.1f dB; i %+.1f dB at 2250 against 1150; A's chord %+.1f dB at C#5 against D5, "
                 "level %+.1f dB\n",
                 aShape, level (a, 0.5, 3.5) - level (steady, 0.5, 3.5), iShape, chordShape, level (chord, 0.5, 3.5) - level (steady, 0.5, 3.5));
    CHECK (aShape > 15.0 && iShape > 10.0 && chordShape > 15.0);
    CHECK (std::abs (level (a, 0.5, 3.5) - level (steady, 0.5, 3.5) + 3.0) < 2.0 && std::abs (level (chord, 0.5, 3.5) - level (steady, 0.5, 3.5) + 3.0) < 2.0);
    // (2026-11-08 review) Two dense panes overlapping: the grain keeps its level (5 % as it was,
    // the panes the rest); the glass as loud at 44.1 and 96 kHz.
    {
        gss::Room two;
        two.panes[0] = { 1.0f, 0.0f, 0.5f, 0.5f, gss::GlassColour::a };
        two.panes[1] = { 1.0f, 0.0f, 0.5f, 0.5f, gss::GlassColour::o };
        float out[gss::room::numSends] {};
        float dry = 1.0f;
        gss::room::sendsAt (two, 0.0f, 0.5f, out, dry);
        const float whole = dry + dry * (out[gss::room::glassSend] + out[gss::room::glassSend + 1]);
        const auto glassAt = [&] (int rate) {
            gss::dsp::Glass g;
            g.prepare (rate);
            g.setColour (gss::GlassColour::a, aMajor, nullptr, 0);
            std::vector<float> in (static_cast<std::size_t> (3 * rate)), l (in.size(), 0.0f), r (in.size(), 0.0f);
            for (std::size_t i = 0; i < in.size(); ++i)  // (a tone at its first formant: as loud at any rate)
                in[i] = static_cast<float> (0.3 * std::sin (6.283185307179586 * 800.0 * static_cast<double> (i) / rate));
            for (std::size_t at = 0; at < in.size(); at += 256)
                g.process (in.data() + at, in.data() + at, l.data() + at, r.data() + at, static_cast<int> (std::min<std::size_t> (256, in.size() - at)));
            double a = 0.0, b = 0.0;
            for (std::size_t i = in.size() / 3; i < in.size(); ++i)
            {
                a += static_cast<double> (l[i]) * l[i];
                b += static_cast<double> (in[i]) * in[i];
            }
            return 10.0 * std::log10 (a / b);
        };
        const double at44 = glassAt (44100), at96 = glassAt (96000);
        std::printf ("  glass: two dense panes overlapping: %.0f %% as it was, all together %.2f of the grain; a at 44.1 kHz %+.1f dB, at 96 kHz %+.1f\n",
                     100.0 * dry, static_cast<double> (whole), at44, at96);
        CHECK (std::abs (whole - 1.0f) < 1e-4f && dry >= 0.0499f);
        CHECK (std::abs (at44 - at96) < 0.5);
    }
}

// Stage 5e, the room's objects (2026-11-08): the gravity well.
void testSpaceObjects()
{
    const int sr = 48000;
    // A 1 kHz tone in grains (120 ms), the well where the cloud is, or far from it.
    const std::size_t n = std::size_t { 1 } << 18;
    std::vector<float> tone (n);
    for (std::size_t i = 0; i < n; ++i)
        tone[i] = static_cast<float> (0.5 * std::sin (6.283185307179586 * 1000.0 * static_cast<double> (i) / sr));
    gss::GrainSource src;
    src.ring[0] = src.ring[1] = tone.data();
    src.mask = n - 1;
    src.validFrom = 0;
    src.readyEnd = static_cast<std::int64_t> (n);
    const auto grains = [&] (const gss::GravityWell& well, int& displaced) {
        gss::GrainEngine e;
        e.prepare (sr, 1);
        gss::GrainSettings s;
        s.startSec = 0.5;
        s.speed = 0.0;
        s.lengthScale = 4.0;
        e.start (s, 9, 1);
        e.setWell (well);
        const int total = 4 * sr;
        std::vector<float> l (static_cast<std::size_t> (total)), r (l.size());
        for (int at = 0; at < total; at += 256)
            e.render (&src, l.data() + at, r.data() + at, std::min (256, total - at));
        displaced = e.displacedGrains();
        l.insert (l.end(), r.begin(), r.end());
        return l;
    };
    const auto centroid = [sr] (const std::vector<float>& x) {
        const int n2 = 65536;
        gss::dsp::RealFft fft (n2);
        std::vector<float> frame (static_cast<std::size_t> (n2));
        const std::size_t at = x.size() / 2 - static_cast<std::size_t> (n2);  // (the left channel's end)
        for (int i = 0; i < n2; ++i)
            frame[static_cast<std::size_t> (i)] = x[at + static_cast<std::size_t> (i)] * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * i / n2));
        std::vector<std::complex<float>> spec (static_cast<std::size_t> (fft.numBins()));
        fft.forward (frame.data(), spec.data());
        double sum = 0.0, weighted = 0.0;
        for (std::size_t b = 0; b < spec.size(); ++b)
        {
            const double hz = static_cast<double> (b) * sr / n2;
            if (hz < 300.0 || hz > 1100.0)
                continue;
            sum += std::norm (spec[b]);
            weighted += std::norm (spec[b]) * hz;
        }
        return weighted / std::max (sum, 1e-30);
    };
    const auto db = [] (const std::vector<float>& x) {
        double s = 0.0;
        for (float v : x)
            s += static_cast<double> (v) * v;
        return 10.0 * std::log10 (s / static_cast<double> (std::max<std::size_t> (1, x.size())) + 1e-30);
    };
    int d0 = 0, d1 = 0, d2 = 0;
    gss::GravityWell near;
    near.amount = 1.0f;
    near.x = 0.0f;
    near.z = 0.0f;
    gss::GravityWell far = near;
    far.x = 1.0f;
    far.z = 1.0f;
    const auto none = grains ({}, d0), pulled = grains (near, d1), away = grains (far, d2);
    // The well beside the cloud (0.3 to the right): the grains drawn that way.
    gss::GravityWell beside = near;
    beside.x = 0.3f;
    int d3 = 0;
    const auto drawn = grains (beside, d3);
    const auto half = drawn.size() / 2;
    const std::vector<float> dl (drawn.begin(), drawn.begin() + static_cast<std::ptrdiff_t> (half)), dr (drawn.begin() + static_cast<std::ptrdiff_t> (half), drawn.end());
    std::printf ("  objects, the gravity well on 1 kHz grains: at the cloud %.0f Hz (without %.0f), level %+.1f dB; far from it %s; beside it "
                 "(right) L-R %+.1f dB; grains moved %d\n",
                 centroid (pulled), centroid (none), db (pulled) - db (none), away == none ? "as without" : "CHANGED", db (dl) - db (dr), d0 + d1 + d2 + d3);
    CHECK (centroid (none) > 995.0 && centroid (pulled) < 900.0 && db (pulled) < db (none) - 1.0);
    CHECK (away == none);
    CHECK (db (dl) - db (dr) < -1.0);
    CHECK (d0 + d1 + d2 + d3 == 0);

    // Through the instrument: grains (0.3) and tiles (0.9), the well at the layers' cloud; off with
    // leftovers (place, size) as the default.
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 3.0);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    const auto play = [&] (float shape, const gss::GravityWell& well) {
        gss::Instrument inst;
        inst.prepare (asset, layouts, nullptr, 256);
        gss::InstrumentSettings s;
        s.grains.shape = shape;
        s.grains.startSec = 1.0;
        s.well = well;
        inst.setSettings (s);
        inst.setOffline (true);
        return playPhrase (inst, { { 60, 0, 0.0, 1.2 } }, sr, 1.5, 256);
    };
    gss::GravityWell leftovers;
    leftovers.x = -0.7f;
    leftovers.size = 0.9f;
    for (float shape : { 0.3f, 0.9f })
    {
        const auto dry = play (shape, {}), off = play (shape, leftovers), on = play (shape, near);
        std::printf ("  objects, the gravity well through the instrument (shape %.1f): off with leftovers %s; at the cloud %+.1f dB\n", static_cast<double> (shape),
                     off == dry ? "as the default" : "CHANGED", db (on) - db (dry));
        CHECK (off == dry);
        CHECK (db (on) < db (dry) - 0.5);
    }
    // The fog (stage 5e): the layers far back ring on after the note (grains and tiles); near by
    // they send nothing (as without); off with leftovers as the default.
    const auto withFog = [&] (float shape, float distance, const gss::RoomFog& f) {
        gss::Instrument inst;
        inst.prepare (asset, layouts, nullptr, 256);
        gss::InstrumentSettings s;
        s.grains.shape = shape;
        s.grains.startSec = 1.0;
        s.releaseSec = 0.1;
        for (auto& p : s.places)
            p = { 0.0f, distance, distance > 0.0f ? 0.2f : 0.0f };  // (near by: right at the front)
        s.room.fog = f;
        inst.setSettings (s);
        inst.setOffline (true);
        return playPhrase (inst, { { 60, 0, 0.0, 1.0 } }, sr, 4.0, 256);
    };
    const auto tailDb = [&] (const std::vector<float>& x) {
        const std::vector<float> left (x.begin(), x.begin() + static_cast<std::ptrdiff_t> (x.size() / 2));
        double s = 0.0;
        for (std::size_t i = static_cast<std::size_t> (2.0 * sr); i < static_cast<std::size_t> (3.0 * sr); ++i)
            s += static_cast<double> (left[i]) * left[i];
        double body = 0.0;
        for (std::size_t i = static_cast<std::size_t> (0.3 * sr); i < static_cast<std::size_t> (0.9 * sr); ++i)
            body += static_cast<double> (left[i]) * left[i];
        return 10.0 * std::log10 ((s / sr + 1e-30) / (body / (0.6 * sr) + 1e-30));
    };
    gss::RoomFog thick;
    thick.thicken = 1.0f;
    gss::RoomFog leftover;
    leftover.tail = 0.9f;
    leftover.inKey = 0.1f;
    for (float shape : { 0.3f, 0.9f })
    {
        const auto dryFar = withFog (shape, 1.0f, {}), foggy = withFog (shape, 1.0f, thick);
        const auto near0 = withFog (shape, 0.0f, {}), nearFog = withFog (shape, 0.0f, thick), off = withFog (shape, 1.0f, leftover);
        std::printf ("  objects, fog (shape %.1f): 1 .. 2 s after the note, against the note: %+.1f dB with it, %+.1f dB without; near by %s; "
                     "off with leftovers %s\n",
                     static_cast<double> (shape), tailDb (foggy), tailDb (dryFar), nearFog == near0 ? "as without" : "CHANGED",
                     off == dryFar ? "as the default" : "CHANGED");
        CHECK (tailDb (foggy) > tailDb (dryFar) + 20.0 && tailDb (foggy) > -30.0);
        CHECK (nearFog == near0);
        CHECK (off == dryFar);
    }
    // (2026-11-08 review) Moving grains send too (an orbiting cloud far back, the fog); the well
    // and the fog are a note's own: turned off, the notes after it are as without them.
    {
        gss::GrainMotion orbit;
        orbit.kind = gss::Motion::orbit;
        orbit.amount = 0.6f;
        const auto moving = [&] (const gss::RoomFog& f) {
            gss::Instrument inst;
            inst.prepare (asset, layouts, nullptr, 256);
            gss::InstrumentSettings s;
            s.grains.shape = 0.3f;
            s.grains.startSec = 1.0;
            s.releaseSec = 0.1;
            for (auto& p : s.places)
                p = { 0.0f, 0.8f, 0.2f };
            s.motions.fill (orbit);
            s.room.fog = f;
            inst.setSettings (s);
            inst.setOffline (true);
            return playPhrase (inst, { { 60, 0, 0.0, 1.0 } }, sr, 4.0, 256);
        };
        const double orbitFog = tailDb (moving (thick)), orbitDry = tailDb (moving ({}));
        // A note with the well on, then off: the notes after it.
        const auto later = [&] (bool firstWith) {
            gss::Instrument inst;
            inst.prepare (asset, layouts, nullptr, 256);
            gss::InstrumentSettings s;
            s.grains.shape = 0.3f;
            s.grains.startSec = 1.0;
            s.releaseSec = 0.05;
            if (firstWith)
                s.well = near;  // (the fog's own tail would ring on into the later notes, as it should)
            inst.setSettings (s);
            inst.setOffline (true);
            const int total = 4 * sr;
            std::vector<float> l (static_cast<std::size_t> (total)), r (l.size());
            for (int at = 0, n = 0; at < total; at += 256)
            {
                if (at == 0)
                    inst.noteOn (60, 0, 1.0f, 0);
                if (at == 256 * 40)
                {
                    inst.noteOff (60, 0);
                    s.well = {};
                    inst.setSettings (s);
                }
                if (at >= 256 * 400 && at % (256 * 60) == 0 && n < 5)  // (from 2.1 s: five notes, every voice used again)
                {
                    inst.noteOn (62 + n, n, 1.0f, 0);
                    ++n;
                }
                inst.render (l.data() + at, r.data() + at, std::min (256, total - at));
            }
            return std::vector<float> (l.begin() + 256 * 400, l.end());
        };
        const bool clean = later (true) == later (false);
        std::printf ("  objects: an orbiting cloud far back, 1 .. 2 s after the note: %+.1f dB with the fog, %+.1f dB without; the notes after the well "
                     "was turned off %s\n",
                     orbitFog, orbitDry, clean ? "as without them" : "NOT AS WITHOUT");
        CHECK (orbitFog > orbitDry + 20.0 && orbitFog > -35.0);
        CHECK (clean);
    }
    // The strings and the glass through the instrument: the layers at the strings' depth ring them
    // on after the note, far from it nothing is sent (as without); a pane of a where the layers are
    // colours them (800 Hz against 2 kHz up on the dry).
    {
        const auto room = [&] (float layerZ, const gss::Room& r) {
            gss::Instrument inst;
            inst.prepare (asset, layouts, nullptr, 256);
            gss::InstrumentSettings s;
            s.grains.shape = 0.3f;
            s.grains.startSec = 1.0;
            s.releaseSec = 0.1;
            for (auto& p : s.places)
                p = { 0.0f, layerZ, layerZ > 0.0f ? 0.2f : 0.0f };
            s.room = r;
            inst.setSettings (s);
            inst.setOffline (true);
            return playPhrase (inst, { { 60, 0, 0.0, 1.0 } }, sr, 4.0, 256);
        };
        gss::Room withStrings;
        withStrings.strings.amount = 1.0f;
        withStrings.strings.z = 0.7f;
        const double ringing = tailDb (room (0.7f, withStrings)), still = tailDb (room (0.7f, {}));
        const bool farFrom = room (0.0f, withStrings) == room (0.0f, {});
        gss::Room withGlass;
        withGlass.panes[0] = { 0.9f, 0.0f, 0.5f, 0.5f, gss::GlassColour::a };
        const auto coloured = room (0.5f, withGlass), plain = room (0.5f, {});
        const auto tilt = [&] (const std::vector<float>& x) {
            const std::vector<float> left (x.begin(), x.begin() + static_cast<std::ptrdiff_t> (x.size() / 2));
            std::vector<float> part (left.begin(), left.begin() + 2 * sr);
            double total = 0.0;
            return 10.0 * std::log10 ((bandEnergy (part, sr, 700.0, 900.0, total) + 1e-30) / (bandEnergy (part, sr, 1900.0, 2100.0, total) + 1e-30));
        };
        std::printf ("  objects, strings: the layers at their depth, 1 .. 2 s after the note %+.1f dB (without %+.1f); far from them %s; glass a where "
                     "the layers are: 800 Hz against 2 kHz %+.1f dB (dry %+.1f)\n",
                     ringing, still, farFrom ? "as without" : "CHANGED", tilt (coloured), tilt (plain));
        CHECK (ringing > still + 20.0 && ringing > -45.0);
        CHECK (farFrom);
        CHECK (tilt (coloured) > tilt (plain) + 3.0);
    }
}

void testMotion()
{
    const int sr = 48000;
    const std::size_t n = std::size_t { 1 } << 18;
    std::vector<float> lowL (n), lowR (n), highL (n), highR (n);
    for (std::size_t i = 0; i < n; ++i)
    {
        const double t = static_cast<double> (i) / sr;
        lowL[i] = static_cast<float> (0.5 * std::sin (6.283185307179586 * 100.0 * t));
        lowR[i] = static_cast<float> (0.5 * std::cos (6.283185307179586 * 100.0 * t));
        highL[i] = static_cast<float> (0.5 * std::sin (6.283185307179586 * 8000.0 * t));
        highR[i] = static_cast<float> (0.5 * std::cos (6.283185307179586 * 8000.0 * t));
    }
    const auto sourceOf = [n] (const std::vector<float>& a, const std::vector<float>& b) {
        gss::GrainSource s;
        s.ring[0] = a.data();
        s.ring[1] = b.data();
        s.mask = n - 1;
        s.validFrom = 0;
        s.readyEnd = static_cast<std::int64_t> (n);
        return s;
    };
    const gss::GrainSource low = sourceOf (lowL, lowR), high = sourceOf (highL, highR);
    const int total = 5 * sr;
    const auto render = [&] (const gss::GrainSource& src, const gss::GrainMotion& motion, float bandPlace, std::vector<float>& l, std::vector<float>& r) {
        gss::GrainEngine e;
        e.prepare (sr, 1);
        gss::GrainSettings s;
        s.startSec = 0.5;
        s.speed = 0.0;
        s.lengthScale = 4.0;  // (120 ms grains)
        e.start (s, 7, 1);
        e.setMotion (0, motion, bandPlace);
        l.assign (static_cast<std::size_t> (total), 0.0f);
        r.assign (l.size(), 0.0f);
        for (int at = 0; at < total; at += 256)
            e.render (&src, l.data() + at, r.data() + at, std::min (256, total - at));
    };
    const auto db = [] (const std::vector<float>& x, std::size_t a, std::size_t b) {
        double sum = 0.0;
        for (std::size_t i = a; i < b && i < x.size(); ++i)
            sum += static_cast<double> (x[i]) * x[i];
        return 10.0 * std::log10 (sum / static_cast<double> (std::max<std::size_t> (1, b - a)) + 1e-30);
    };
    std::vector<float> l, r, l0, r0;
    // Swing: left louder, then right louder (0.25 s windows over 5 s).
    gss::GrainMotion swing;
    swing.kind = gss::Motion::swing;
    swing.amount = 1.0f;
    render (low, swing, 0.5f, l, r);
    double most = -100.0, least = 100.0;
    for (std::size_t a = static_cast<std::size_t> (sr / 2); a + sr / 4 <= l.size(); a += sr / 4)
    {
        const double d = db (l, a, a + sr / 4) - db (r, a, a + sr / 4);
        most = std::max (most, d);
        least = std::min (least, d);
    }
    // Recede and fall: quieter, darker (the 8 kHz pair) against no motion.
    render (high, gss::GrainMotion {}, 0.5f, l0, r0);
    gss::GrainMotion recede;
    recede.kind = gss::Motion::recede;
    recede.amount = 1.0f;
    render (high, recede, 0.5f, l, r);
    const double still = db (l0, sr, l0.size()) + 0.0, receded = db (l, sr, l.size());
    gss::GrainMotion fall;
    fall.flow = gss::Flow::fall;
    fall.amount = 1.0f;
    render (high, fall, 0.5f, l, r);
    const double fallen = db (l, sr, l.size());
    // Spectral: the low band left, the high band right.
    gss::GrainMotion spectral;
    spectral.kind = gss::Motion::spectral;
    spectral.amount = 1.0f;
    render (low, spectral, 0.0f, l, r);
    const double lowSide = db (l, sr, l.size()) - db (r, sr, r.size());
    render (high, spectral, 1.0f, l, r);
    const double highSide = db (l, sr, l.size()) - db (r, sr, r.size());
    // The cloud's movements (2026-11-07, made stronger): orbit left and right in turn, its level
    // falling behind; drift from the middle over to the right; breathe quieter and louder.
    const auto range = [&] (const gss::GrainMotion& m, double& lo, double& hi, double& first, double& levelLo, double& levelHi) {
        render (low, m, 0.5f, l, r);
        lo = levelLo = 100.0;
        hi = levelHi = -100.0;
        first = 0.0;
        for (std::size_t a = static_cast<std::size_t> (sr / 8); a + sr / 4 <= l.size(); a += sr / 4)
        {
            const double dl = db (l, a, a + sr / 4), dr = db (r, a, a + sr / 4), d = dl - dr;
            const double level = 10.0 * std::log10 (std::pow (10.0, dl / 10.0) + std::pow (10.0, dr / 10.0));
            if (a == static_cast<std::size_t> (sr / 8))
                first = d;
            lo = std::min (lo, d);
            hi = std::max (hi, d);
            levelLo = std::min (levelLo, level);
            levelHi = std::max (levelHi, level);
        }
    };
    gss::GrainMotion orbit, drift, breathe;
    orbit.kind = gss::Motion::orbit;
    orbit.amount = 1.0f;
    drift.kind = gss::Motion::drift;
    drift.amount = 1.0f;
    breathe.kind = gss::Motion::breathe;
    breathe.amount = 1.0f;
    breathe.barSec = 2.0f;
    double oLo = 0.0, oHi = 0.0, oFirst = 0.0, oLevelLo = 0.0, oLevelHi = 0.0, dLo = 0.0, dHi = 0.0, dFirst = 0.0, dLevelLo = 0.0, dLevelHi = 0.0;
    double bLo = 0.0, bHi = 0.0, bFirst = 0.0, bLevelLo = 0.0, bLevelHi = 0.0;
    range (orbit, oLo, oHi, oFirst, oLevelLo, oLevelHi);
    range (drift, dLo, dHi, dFirst, dLevelLo, dLevelHi);
    range (breathe, bLo, bHi, bFirst, bLevelLo, bLevelHi);
    std::printf ("  motion: swing L-R %+.1f .. %+.1f dB; 8 kHz recede %+.1f dB, fall %+.1f dB against still; spectral low L-R %+.1f dB, high %+.1f dB\n",
                 least, most, receded - still, fallen - still, lowSide, highSide);
    std::printf ("  motion: orbit L-R %+.1f .. %+.1f dB, level over %.1f dB; drift L-R from %+.1f to %+.1f dB; breathe level over %.1f dB, L-R %+.1f .. %+.1f\n",
                 oLo, oHi, oLevelHi - oLevelLo, dFirst, dLo, bLevelHi - bLevelLo, bLo, bHi);
    CHECK (most > 10.0 && least < -10.0);
    CHECK (receded < still - 2.0 && fallen < still - 1.5);
    CHECK (lowSide > 6.0 && highSide < -6.0);
    CHECK (oHi > 6.0 && oLo < -6.0 && oLevelHi - oLevelLo > 2.0);
    CHECK (std::abs (dFirst) < 3.0 && dLo < -10.0);
    CHECK (bLevelHi - bLevelLo > 3.0 && std::abs (bLo) < 1.5 && std::abs (bHi) < 1.5);

    // The tiles (shape 0.9): swing on every layer, left and right in turn.
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 6.0);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    gss::InstrumentSettings s;
    s.grains.shape = 0.9f;
    s.grains.speed = 0.0;
    s.grains.startSec = 2.0;
    s.motions.fill (swing);
    gss::Instrument instrument;
    instrument.prepare (asset, layouts, nullptr, 256);
    instrument.setSettings (s);
    instrument.setOffline (true);
    auto x = playPhrase (instrument, { { 60, 0, 0.0, 5.0 } }, sr, 5.0, 256);
    const std::size_t half = x.size() / 2;
    std::vector<float> tl (x.begin(), x.begin() + static_cast<std::ptrdiff_t> (half)), tr (x.begin() + static_cast<std::ptrdiff_t> (half), x.end());
    double tMost = -100.0, tLeast = 100.0;
    for (std::size_t a = static_cast<std::size_t> (sr); a + sr / 4 <= tl.size(); a += sr / 4)
    {
        const double d = db (tl, a, a + sr / 4) - db (tr, a, a + sr / 4);
        tMost = std::max (tMost, d);
        tLeast = std::min (tLeast, d);
    }
    std::printf ("  motion: the tiles swinging L-R %+.1f .. %+.1f dB\n", tLeast, tMost);
    CHECK (tMost > 2.0 && tLeast < -2.0);

    // Off is off (2026-11-07 review): motions off but with amounts and phases of their own, the
    // layers all in one place away (the attacks following them as one cloud), as without them;
    // and moving grains the same whatever the block size.
    const gss::SlotAsset small = arpeggioNoiseAsset (sr, 3.0);
    gss::TimeBandLayoutTable smallLayouts;
    smallLayouts.build (sr, small.fftSize, gss::timeBandSemitones (0.6f));
    const auto phrase = [&] (const gss::InstrumentSettings& settings, int block) {
        gss::Instrument inst;
        inst.prepare (small, smallLayouts, nullptr, 256);
        inst.setSettings (settings);
        inst.setOffline (true);
        return playPhrase (inst, { { 60, 0, 0.0, 1.5 } }, sr, 1.5, block);
    };
    gss::InstrumentSettings plain;
    plain.grains.shape = 0.3f;
    plain.places.fill ({ 0.0f, 0.4f, 0.0f });
    gss::InstrumentSettings leftovers = plain;
    for (std::size_t k = 0; k < leftovers.motions.size(); ++k)
    {
        leftovers.motions[k].amount = 0.1f * static_cast<float> (k);
        leftovers.motions[k].phase = 1.7f * static_cast<float> (k);
        leftovers.motions[k].barSec = 1.0f + static_cast<float> (k);
    }
    const auto a = phrase (plain, 256), b = phrase (leftovers, 256);
    gss::InstrumentSettings moving = plain;
    gss::GrainMotion orbitFall;
    orbitFall.kind = gss::Motion::orbit;
    orbitFall.flow = gss::Flow::fall;
    orbitFall.amount = 0.8f;
    moving.motions.fill (orbitFall);
    const auto c256 = phrase (moving, 256), c700 = phrase (moving, 700);
    double offDiff = 0.0, blockDiff = 0.0;
    for (std::size_t i = 0; i < std::min (a.size(), b.size()); ++i)
        offDiff = std::max (offDiff, static_cast<double> (std::abs (a[i] - b[i])));
    for (std::size_t i = 0; i < std::min (c256.size(), c700.size()); ++i)
        blockDiff = std::max (blockDiff, static_cast<double> (std::abs (c256[i] - c700[i])));
    std::printf ("  motion: off with leftovers against plain: %.3g; moving at blocks of 256 and 700: %.3g\n", offDiff, blockDiff);
    CHECK (offDiff == 0.0 && blockDiff < 1.0e-5);

    // A restart mid-note (Position moved when the swing is furthest right) goes on with the
    // swing where it is, not back from the middle (2026-11-07).
    gss::InstrumentSettings swinging;
    swinging.grains.shape = 0.3f;
    swinging.grains.startSec = 2.0;
    swinging.motions.fill (swing);
    const LiveRun steady = playLive (asset, layouts, swinging, 1.8, 1.8, [] (double, gss::InstrumentSettings&) {});
    const LiveRun moved = playLive (asset, layouts, swinging, 1.8, 1.8, [] (double t, gss::InstrumentSettings& s) {
        if (t >= 1.15)
            s.grains.startSec = 3.0;
    });
    const auto side = [&] (const LiveRun& run) {
        const auto a = static_cast<std::size_t> (1.35 * sr), b = static_cast<std::size_t> (1.6 * sr);
        return db (run.left, a, b) - db (run.right, a, b);
    };
    std::printf ("  motion: restarted at 1.15 s (%d restart): L-R %+.1f dB after it, %+.1f held on\n", moved.stats.restarts, side (moved), side (steady));
    CHECK (moved.stats.restarts == 1 && side (steady) < -8.0 && std::abs (side (moved) - side (steady)) < 3.0);

    // The tempo changed mid-note (2026-11-07 review): breathing keeps the bar the note began with
    // (no jump: the same render), nothing restarted.
    gss::InstrumentSettings breathing = swinging;
    breathing.motions.fill (breathe);
    const LiveRun kept = playLive (asset, layouts, breathing, 1.5, 1.5, [] (double, gss::InstrumentSettings&) {});
    const LiveRun retimed = playLive (asset, layouts, breathing, 1.5, 1.5, [] (double t, gss::InstrumentSettings& s) {
        for (auto& m : s.motions)
            m.barSec = t >= 0.7 ? 1.7f : 2.0f;
    });
    std::printf ("  motion: the tempo changed mid-note: breathing %s, %d restarts\n", kept.left == retimed.left ? "as it was" : "JUMPED", retimed.stats.restarts);
    CHECK (kept.left == retimed.left && retimed.stats.restarts == 0);

    // The clocks (2026-11-08): a second note 1.2 s after the first, the swing (4.8 s) by then a
    // quarter on, furthest right. Retrig, it starts from the middle again (as the first did);
    // free, from where the swing has got to (as a note held on there is). Auto swings free and
    // drifts with each note (the same renders as set by hand). The song's time put at 1.2 s
    // before a free note starts it there; put anywhere while a note sounds, the note as it was;
    // the clock changed mid-note waits for the next note (the same render, nothing restarted).
    gss::InstrumentSettings clocked = swinging;
    clocked.releaseSec = 0.05;  // (the first note gone before the second)
    const auto clockRun = [&] (const gss::InstrumentSettings& settings, const std::vector<PhraseNote>& notes, double seconds, double songFrom = -1.0,
                               double songSec = 0.0) {
        gss::Instrument inst;
        inst.prepare (asset, layouts, nullptr, 256);
        inst.setSettings (settings);
        inst.setOffline (true);
        const auto total = static_cast<std::int64_t> (seconds * sr);
        std::vector<float> l (static_cast<std::size_t> (total), 0.0f), r (l.size(), 0.0f);
        bool songSet = false;
        for (std::int64_t at = 0; at < total; at += 256)
        {
            const int count = static_cast<int> (std::min<std::int64_t> (256, total - at));
            if (songFrom >= 0.0 && ! songSet && static_cast<double> (at) >= songFrom * sr)
            {
                inst.setSongTime (songSec, songSec / 2.4);
                songSet = true;
            }
            for (const auto& note : notes)
            {
                const auto on = static_cast<std::int64_t> (note.at * sr), off = static_cast<std::int64_t> ((note.at + note.length) * sr);
                if (on >= at && on < at + count)
                    inst.noteOn (note.key, note.steps, 1.0f, static_cast<int> (on - at));
                if (off >= at && off < at + count)
                    inst.noteOff (note.key, static_cast<int> (off - at));
            }
            inst.render (l.data() + at, r.data() + at, count);
        }
        l.insert (l.end(), r.begin(), r.end());
        return l;
    };
    const auto sideOf = [&] (const std::vector<float>& x, double from, double to) {
        const std::size_t half = x.size() / 2, a = static_cast<std::size_t> (from * sr), b = std::min (half, static_cast<std::size_t> (to * sr));
        double l = 0.0, r = 0.0;
        for (std::size_t i = a; i < b; ++i)
        {
            l += static_cast<double> (x[i]) * x[i];
            r += static_cast<double> (x[half + i]) * x[half + i];
        }
        return 10.0 * std::log10 ((l + 1e-20) / (r + 1e-20));
    };
    const auto withClock = [] (gss::InstrumentSettings s, gss::Motion kind, gss::MotionClock clock) {
        for (auto& m : s.motions)
        {
            m.kind = kind;
            m.clock = clock;
        }
        return s;
    };
    const std::vector<PhraseNote> twoNotesList { { 60, 0, 0.0, 0.9 }, { 60, 0, 1.2, 0.6 } };
    const auto retrigTwo = clockRun (withClock (clocked, gss::Motion::swing, gss::MotionClock::retrig), twoNotesList, 1.8);
    const auto freeTwo = clockRun (withClock (clocked, gss::Motion::swing, gss::MotionClock::free), twoNotesList, 1.8);
    const auto autoTwo = clockRun (withClock (clocked, gss::Motion::swing, gss::MotionClock::automatic), twoNotesList, 1.8);
    const auto heldOn = clockRun (withClock (clocked, gss::Motion::swing, gss::MotionClock::free), { { 60, 0, 0.0, 1.8 } }, 1.8);
    const double firstStart = sideOf (retrigTwo, 0.05, 0.3), retrigSecond = sideOf (retrigTwo, 1.25, 1.5), freeSecond = sideOf (freeTwo, 1.25, 1.5),
                 heldThere = sideOf (heldOn, 1.25, 1.5);
    const auto driftRetrig = clockRun (withClock (clocked, gss::Motion::drift, gss::MotionClock::retrig), twoNotesList, 1.8);
    const auto driftAuto = clockRun (withClock (clocked, gss::Motion::drift, gss::MotionClock::automatic), twoNotesList, 1.8);
    const auto driftFree = clockRun (withClock (clocked, gss::Motion::drift, gss::MotionClock::free), twoNotesList, 1.8);
    std::printf ("  motion clocks: the second note's swing L-R %+.1f dB retrig (the first note's start %+.1f), %+.1f free (held on %+.1f); "
                 "auto swing %s free, auto drift %s retrig (free drift %s)\n",
                 retrigSecond, firstStart, freeSecond, heldThere, autoTwo == freeTwo ? "as" : "NOT AS", driftAuto == driftRetrig ? "as" : "NOT AS",
                 driftFree != driftRetrig ? "differs" : "THE SAME");
    // (each note its own grains: a few dB apart on the same path)
    CHECK (std::abs (retrigSecond - firstStart) < 4.0 && freeSecond < -10.0 && std::abs (freeSecond - heldThere) < 5.0 && retrigSecond > freeSecond + 15.0);
    CHECK (autoTwo == freeTwo && driftAuto == driftRetrig && driftFree != driftRetrig);
    const gss::InstrumentSettings freeSwing = withClock (clocked, gss::Motion::swing, gss::MotionClock::free);
    const auto fromSong = clockRun (freeSwing, { { 60, 0, 0.0, 0.6 } }, 0.6, 0.0, 1.2);
    const auto plainOne = clockRun (freeSwing, { { 60, 0, 0.0, 1.2 } }, 1.2);
    const auto songMidNote = clockRun (freeSwing, { { 60, 0, 0.0, 1.2 } }, 1.2, 0.5, 30.0);
    const LiveRun clockKept = playLive (asset, layouts, withClock (clocked, gss::Motion::swing, gss::MotionClock::retrig), 1.2, 1.2,
                                        [] (double, gss::InstrumentSettings&) {});
    const LiveRun clockSwitched = playLive (asset, layouts, withClock (clocked, gss::Motion::swing, gss::MotionClock::retrig), 1.2, 1.2,
                                            [] (double t, gss::InstrumentSettings& s) {
                                                for (auto& m : s.motions)
                                                    m.clock = t >= 0.4 ? gss::MotionClock::free : gss::MotionClock::retrig;
                                            });
    std::printf ("  motion clocks: a free note with the song at 1.2 s L-R %+.1f dB (from the start %+.1f); the song moved mid-note: %s; "
                 "the clock switched mid-note: %s, %d restarts\n",
                 sideOf (fromSong, 0.05, 0.3), sideOf (plainOne, 0.05, 0.3), songMidNote == plainOne ? "the note as it was" : "JUMPED",
                 clockKept.left == clockSwitched.left ? "the note as it was" : "JUMPED", clockSwitched.stats.restarts);
    CHECK (sideOf (fromSong, 0.05, 0.3) < -10.0 && sideOf (plainOne, 0.05, 0.3) > -6.0 && songMidNote == plainOne);
    CHECK (clockKept.left == clockSwitched.left && clockSwitched.stats.restarts == 0);
    // Breathing free goes by the song's bar, not its seconds (2026-11-08 review: on the bars
    // through tempo changes): a note at bar 2 exactly as one at the start whatever the seconds;
    // half a bar on, far back (quieter).
    const gss::InstrumentSettings freeBreath = withClock (clocked, gss::Motion::breathe, gss::MotionClock::free);
    const auto breathAt = [&] (double seconds, double bars) {
        gss::Instrument inst;
        inst.prepare (asset, layouts, nullptr, 256);
        inst.setSettings (freeBreath);
        inst.setOffline (true);
        inst.setSongTime (seconds, bars);
        return playPhrase (inst, { { 60, 0, 0.0, 0.6 } }, sr, 0.6, 256);
    };
    const auto barStart = breathAt (0.0, 0.0), barTwo = breathAt (100.3, 2.0), halfBar = breathAt (0.0, 2.5);
    double barDiff = 0.0;
    for (std::size_t i = 0; i < barStart.size(); ++i)
        barDiff = std::max (barDiff, static_cast<double> (std::abs (barStart[i] - barTwo[i])));
    const auto levelOf = [&] (const std::vector<float>& x) {
        return meanPower (x, 0.05, 0.5, sr) + meanPower (std::vector<float> (x.begin() + static_cast<std::ptrdiff_t> (x.size() / 2), x.end()), 0.05, 0.5, sr);
    };
    const double halfDb = 10.0 * std::log10 (levelOf (halfBar) / levelOf (barStart));
    std::printf ("  motion clocks: breathing free at bar 2 (100.3 s) against the start: within %.2g; half a bar on %+.1f dB\n", barDiff, halfDb);
    CHECK (barDiff < 1.0e-3 && halfDb < -4.0);

    // For the SPACE page (2026-11-08): the sounding note's clouds as the engines move them. A
    // free swing, the song at 1.2 s: 0.3 s into the note it is that far in on its own clock,
    // free from 1.2 s, and moveAt with it puts the cloud where the sound has it (1.5 s on the
    // swing: right); none before the note, none once it has died away.
    {
        gss::Instrument inst;
        inst.prepare (asset, layouts, nullptr, 256);
        inst.setSettings (freeSwing);
        inst.setOffline (true);
        inst.setSongTime (1.2, 0.5);
        std::array<gss::NoteMotion, gss::Instrument::maxVoices> shownNotes {};
        const int before = inst.displayMotions (shownNotes.data(), static_cast<int> (shownNotes.size()));
        inst.noteOn (60, 0, 1.0f, 0);
        std::vector<float> outL (256), outR (256);
        const int blocks = static_cast<int> (0.3 * sr) / 256;
        for (int i = 0; i < blocks; ++i)
            inst.render (outL.data(), outR.data(), 256);
        const int during = inst.displayMotions (shownNotes.data(), static_cast<int> (shownNotes.size()));
        const gss::NoteMotion note = shownNotes[0];
        const double into = static_cast<double> (blocks * 256) / sr;
        float cloudX = 0.0f, cloudZ = 0.0f, darken = 0.0f;
        gss::placement::moveAt (freeSwing.places[0], note.motions[0], note.seconds, 0.0, 0.0, 0.0f, 0.0f, 0.5f, 0.5f, cloudX, cloudZ, darken);
        inst.noteOff (60, 0);
        for (int i = 0; i < static_cast<int> (0.6 * sr) / 256; ++i)
            inst.render (outL.data(), outR.data(), 256);
        const int after = inst.displayMotions (shownNotes.data(), static_cast<int> (shownNotes.size()));
        std::printf ("  motion shown: %d notes before, %d during (%.3f s in of %.3f, level %.2f, %s from %.2f s: the cloud at x %+.2f), %d after\n", before, during,
                     note.seconds, into, static_cast<double> (note.level), note.motions[0].clock == gss::MotionClock::free ? "free" : "NOT FREE",
                     note.motions[0].clockSec, static_cast<double> (cloudX), after);
        // (its time from when it sounds: the instrument's latency after the note's start)
        CHECK (before == 0 && during == 1 && note.seconds <= into && note.seconds > into - 0.01 && note.level > 0.5f && ! note.whole);
        CHECK (note.motions[0].kind == gss::Motion::swing && note.motions[0].clock == gss::MotionClock::free && std::abs (note.motions[0].clockSec - 1.2) < 1.0e-3);
        CHECK (cloudX > 0.7f && after == 0);
    }
    // ... and the light where the sound is (2026-11-08 review): a free swing held 4.8 s through
    // the grains (shape 0.3) and through the tiles (0.8); every 0.3 s the note shown, through
    // moveAt, against the balance of the 60 ms just played (the cloud there 30 ms before). Where
    // it is well to one side, the sound is on that side.
    for (const float shape : { 0.3f, 0.8f })
    {
        gss::InstrumentSettings held = freeSwing;
        held.grains.shape = shape;
        gss::Instrument inst;
        inst.prepare (asset, layouts, nullptr, 256);
        inst.setSettings (held);
        inst.setOffline (true);
        inst.noteOn (60, 0, 1.0f, 0);
        const int step = static_cast<int> (0.3 * sr) / 256, window = static_cast<int> (0.06 * sr);
        std::vector<float> outL (static_cast<std::size_t> (step * 256)), outR (outL.size());
        int agree = 0, sided = 0;
        double leastDb = 1.0e9;
        for (int k = 0; k < 16; ++k)
        {
            for (int blk = 0; blk < step; ++blk)
                inst.render (outL.data() + blk * 256, outR.data() + blk * 256, 256);
            std::array<gss::NoteMotion, gss::Instrument::maxVoices> shownNow {};
            if (inst.displayMotions (shownNow.data(), static_cast<int> (shownNow.size())) != 1)
                continue;
            float cx = 0.0f, cz = 0.0f, dk = 0.0f;
            gss::placement::moveAt (held.places[0], shownNow[0].motions[0], shownNow[0].seconds - 0.03, 0.0, 0.0, 0.0f, 0.0f, 0.5f, 0.5f, cx, cz, dk);
            double sumL = 1.0e-20, sumR = 1.0e-20;
            for (std::size_t i = outL.size() - static_cast<std::size_t> (window); i < outL.size(); ++i)
            {
                sumL += static_cast<double> (outL[i]) * outL[i];
                sumR += static_cast<double> (outR[i]) * outR[i];
            }
            const double rightDb = 10.0 * std::log10 (sumR / sumL);
            if (std::abs (cx) > 0.5f)
            {
                ++sided;
                const bool same = (cx > 0.0f) == (rightDb > 0.0);
                agree += same ? 1 : 0;
                leastDb = std::min (leastDb, same ? std::abs (rightDb) : -std::abs (rightDb));
            }
        }
        std::printf ("  motion shown against the sound (shape %.1f): %d of %d times the cloud well to one side, the sound there (the least %+.1f dB)\n",
                     static_cast<double> (shape), agree, sided, leastDb);
        CHECK (sided >= 6 && agree == sided && leastDb > 3.0);
    }

    // The scenes (SpaceScenes.h): Still as the defaults exactly; each a place and motion for
    // every layer, the whole sound's and the stagger in range.
    gss::InstrumentSettings stillScene = plain;
    gss::applySpaceScene (gss::spaceScene (0, 4), stillScene, 2.4f);
    gss::InstrumentSettings defaults;
    defaults.grains.shape = 0.3f;
    const bool stillIsPlain = phrase (stillScene, 256) == phrase (defaults, 256);
    bool scenesFit = true;
    for (int i = 0; i < gss::numSpaceScenes; ++i)
        for (const int layers : { 1, 3, 8 })
        {
            const gss::SpaceScene scene = gss::spaceScene (i, layers);
            scenesFit = scenesFit && std::string (scene.name).size() > 0 && scene.stagger >= 0.0f && scene.stagger <= 1.0f;
            for (int k = 0; k < gss::InstrumentSettings::maxLayers; ++k)
            {
                const gss::GrainPlace& g = scene.places[static_cast<std::size_t> (k)];
                const gss::GrainMotion& m = scene.motions[static_cast<std::size_t> (k)];
                scenesFit = scenesFit && g == g.clean() && (i == 0 || m.on()) && (m.movesCloud() ? m.clock == gss::MotionClock::free : m.clock == gss::MotionClock::automatic);
            }
            scenesFit = scenesFit && scene.whole == scene.whole.clean() && (i == 0 || scene.wholeMotion.on());
        }
    std::printf ("  motion: the scene Still %s the defaults; the scenes %s\n", stillIsPlain ? "renders as" : "DIFFERS FROM", scenesFit ? "in range" : "OUT OF RANGE");
    CHECK (stillIsPlain && scenesFit);
}

// Several samples on a track (2026-11-07, step 2): a sample after another on A plays as it does
// alone (its part's engines bound to it); between clips the track is silent; where two clips
// overlap they crossfade by where the playhead is (no dip or bump); one clip right after
// another, a restart at the boundary.
void testTrackPieces()
{
    const int sr = 48000;
    const gss::SlotAsset first = arpeggioNoiseAsset (sr, 3.0);
    std::vector<float> l, r;
    hitsSignal (sr, 3.0, l, r);
    const gss::SlotAsset second = stereoAsset (l, r, sr);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, first.fftSize, gss::timeBandSemitones (0.6f));
    gss::InstrumentSettings base;
    base.grains.shape = 0.5f;
    base.matchLevels = false;  // (each as it is: alone and on the track alike)
    gss::Instrument::Pieces both;
    both.asset[0][0] = &first;
    both.asset[0][1] = &second;
    const auto play = [&] (const gss::Instrument::Pieces* pieces, const gss::SlotAsset& alone, const gss::InstrumentSettings& s, double at,
                           double seconds, gss::Instrument::Stats* stats = nullptr) {
        gss::Instrument instrument;
        if (pieces != nullptr)
            instrument.prepare (*pieces, layouts, nullptr, 256);
        else
            instrument.prepare (alone, nullptr, layouts, nullptr, 256);
        gss::InstrumentSettings t = s;
        t.grains.startSec = at;
        instrument.setSettings (t);
        instrument.setOffline (true);
        auto x = playPhrase (instrument, { { 60, 0, 0.0, seconds } }, sr, seconds, 256);
        if (stats != nullptr)
            *stats = instrument.stats();
        x.resize (x.size() / 2);
        return x;
    };
    const auto rmsDb = [&] (const std::vector<float>& x, double from, double to) {
        double sum = 0.0;
        const auto a = static_cast<std::size_t> (from * sr), b = std::min (x.size(), static_cast<std::size_t> (to * sr));
        for (std::size_t i = a; i < b; ++i)
            sum += static_cast<double> (x[i]) * x[i];
        return 10.0 * std::log10 (sum / std::max<std::size_t> (1, b - a) + 1e-30);
    };
    // The second sample from 4 s (a gap of 1 s after the first): at 4.5 s as the second alone at 0.5 s.
    gss::InstrumentSettings s = base;
    s.clips[2] = gss::Clip { 4.0, -1.0, 0.0, -1.0, false };
    const auto onTrack = play (&both, first, s, 4.5, 1.0);
    const auto alone = play (nullptr, second, base, 0.5, 1.0);
    double worst = 0.0;
    for (std::size_t i = 0; i < std::min (onTrack.size(), alone.size()); ++i)
        worst = std::max (worst, static_cast<double> (std::abs (onTrack[i] - alone[i])));
    // In the gap (from 3.5 s; the next clip from 4 s): silent until it.
    const auto gap = play (&both, first, s, 3.5, 0.45);
    gss::Instrument probe;
    probe.prepare (both, layouts, nullptr, 256);
    std::printf ("  track pieces: the second sample on A at 4.5 s against it alone: worst difference %.2g; in the gap %.1f dB (its own %.1f); "
                 "timeline %.2f s; at 3.5 s piece %d, at 4.5 s piece %d\n",
                 worst, rmsDb (gap, 0.05, 0.45), rmsDb (alone, 0.05, 0.45), probe.timelineSeconds (s), probe.pieceAt (0, s, 3.5), probe.pieceAt (0, s, 4.5));
    CHECK (worst < 1.0e-6 && rmsDb (gap, 0.05, 0.45) < -90.0 && rmsDb (alone, 0.05, 0.45) > -40.0);
    CHECK (std::abs (probe.timelineSeconds (s) - 7.0) < 1.0e-9 && probe.pieceAt (0, s, 3.5) < 0 && probe.pieceAt (0, s, 4.5) == 1);

    // Overlapping by a second (the second from 2 s): through it, from 1 s at speed 1, no dip or
    // bump against the levels either side, and the second sample's after.
    s.clips[2] = gss::Clip { 2.0, -1.0, 0.0, -1.0, false };
    gss::Instrument::Stats through {};
    const auto over = play (&both, first, s, 1.0, 3.0, &through);
    const double before = rmsDb (over, 0.3, 0.9), during = rmsDb (over, 1.2, 1.8), after = rmsDb (over, 2.3, 2.9);
    const auto secondAfter = play (nullptr, second, base, 1.3, 0.8);
    double worstDuring = 0.0;
    for (double from = 1.0; from < 2.0; from += 0.1)
        worstDuring = std::max (worstDuring, std::abs (rmsDb (over, from, from + 0.1) - 0.5 * (before + after)));
    std::printf ("  track pieces: overlapping 2..3 s: %.1f dB before, %.1f during, %.1f after (the second alone there %.1f); "
                 "worst 0.1 s against their mean %.1f dB; %d restarts\n",
                 before, during, after, rmsDb (secondAfter, 0.0, 0.6), worstDuring, through.restarts);
    CHECK (through.restarts >= 1 && std::abs (during - 0.5 * (before + after)) < 3.0 && std::abs (after - rmsDb (secondAfter, 0.0, 0.6)) < 2.0);

    // Within it (its first second at 1..2 s, inside the first's 0..3 s): in over its first quarter,
    // as loud as it alone through the rest of it.
    s.clips[2] = gss::Clip { 1.0, -1.0, 0.0, 1.0, false };
    const auto inside = play (&both, first, s, 0.5, 2.0);
    const auto insideAlone = play (nullptr, second, base, 0.5, 1.5);
    std::printf ("  track pieces: a clip within the first: %.1f dB through its middle, it alone there %.1f dB\n", rmsDb (inside, 1.0, 1.4),
                 rmsDb (insideAlone, 0.5, 0.9));
    CHECK (std::abs (rmsDb (inside, 1.0, 1.4) - rmsDb (insideAlone, 0.5, 0.9)) < 2.0);

    // Right after it (from 3 s): the boundary a restart, the second's sound after it.
    s.clips[2] = gss::Clip { 3.0, -1.0, 0.0, -1.0, false };
    gss::Instrument::Stats abut {};
    const auto next = play (&both, first, s, 2.5, 1.5, &abut);
    std::printf ("  track pieces: one after the other at 3 s: %d restarts; %.1f dB before, %.1f after\n", abut.restarts, rmsDb (next, 0.1, 0.45),
                 rmsDb (next, 0.6, 1.4));
    CHECK (abut.restarts >= 1 && rmsDb (next, 0.6, 1.4) > -40.0);
}

// What Classic splits the sound into (2026-11-07, the editor shows it): one band at shape 0; the
// time engine's layout below 0.5 (as many bands as TimeBandLayout builds, its width), the tiles'
// whole semitones from 0.5 on.
void testClassicBands()
{
    const auto whole = gss::classicBands (0.0f, 48000.0);
    CHECK (whole.whole() && whole.count == 1);
    for (const float shape : { 0.2f, 0.3f, 0.45f })
    {
        const auto b = gss::classicBands (shape, 48000.0);
        gss::TimeBandLayout layout;
        layout.build (48000, 4096, gss::timeBandSemitones (shape));
        std::printf ("  classic bands: shape %.2f: %d of %.2f st (the time layout: %d of %.2f st)\n", shape, b.count, b.semitones,
                     static_cast<int> (layout.bands.size()), layout.bandSemitones);
        CHECK (b.count == static_cast<int> (layout.bands.size()) && std::abs (b.semitones - layout.bandSemitones) < 1.0e-4f);
    }
    const auto tiles = gss::classicBands (0.8f, 48000.0);  // 120^0.2 = 2.6: 3 semitones, 40 Hz .. 20.5 kHz
    std::printf ("  classic bands: shape 0.80: %d of %.0f st; at 44.1 kHz %d\n", tiles.count, tiles.semitones, gss::classicBands (0.8f, 44100.0).count);
    CHECK (tiles.semitones == 3.0f && tiles.count == 37 && gss::classicBands (0.8f, 44100.0).count == 37);
    CHECK (gss::classicBands (1.0f, 48000.0).count == 111 && std::abs (tiles.centreHz (4) - 80.0) < 1.0e-9);
}

void testTracks()
{
    const int sr = 48000;
    const gss::SlotAsset a = arpeggioNoiseAsset (sr, 6.0);
    std::vector<float> l, r;
    hitsSignal (sr, 4.0, l, r);
    const gss::SlotAsset b = stereoAsset (l, r, sr);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, a.fftSize, gss::timeBandSemitones (0.6f));
    const std::vector<PhraseNote> notes { { 60, 0, 0.05, 0.7 }, { 64, 2, 0.8, 0.6 } };
    const auto play = [&] (const gss::SlotAsset* withB, const gss::InstrumentSettings& s) {
        gss::Instrument instrument;
        instrument.prepare (a, withB, layouts, nullptr, 256);
        instrument.setSettings (s);
        instrument.setOffline (true);
        return playPhrase (instrument, notes, sr, 1.6, 256);
    };
    gss::InstrumentSettings base;
    base.grains.shape = 0.5f;
    // A moved to 1 s on the timeline: Position 1.8 s reads it at 0.8 s.
    {
        gss::InstrumentSettings moved = base, plain = base;
        moved.clips[0].start = 1.0;
        moved.grains.startSec = 1.8;
        plain.grains.startSec = 0.8;
        CHECK (play (nullptr, moved) == play (nullptr, plain));
    }
    // A stretched to twice its length (half the speed), and trimmed to 2..4 s.
    {
        gss::InstrumentSettings stretched = base, plain = base;
        stretched.clips[0].length = 12.0;
        stretched.grains.startSec = 3.0;
        plain.grains.startSec = 1.5;
        plain.grains.speed = 0.5;
        CHECK (play (nullptr, stretched) == play (nullptr, plain));
        gss::InstrumentSettings trimmed = base;
        trimmed.clips[0] = { 0.5, -1.0, 2.0, 4.0, false };
        trimmed.grains.startSec = 0.7;
        plain = base;
        plain.grains.startSec = 2.2;
        CHECK (play (nullptr, trimmed) == play (nullptr, plain));
    }
    // The timeline's length; B following A by default.
    gss::Instrument probe;
    probe.prepare (a, &b, layouts, nullptr, 256);
    gss::InstrumentSettings placed = base;
    placed.clips[1] = { 7.0, -1.0, 0.0, -1.0, false };
    const gss::ClipPlace placeB = probe.clipOf (1, placed), followB = probe.clipOf (1, base);
    std::printf ("  tracks: timeline %.2f s with B at 7 s (its own %.2f s); following A: B over %.2f..%.2f s at x%.3f (B / A %.3f)\n",
                 probe.timelineSeconds (placed), placeB.end - placeB.start, followB.start, followB.end, followB.rate, probe.lengthRatioB());
    CHECK (std::abs (probe.timelineSeconds (placed) - 11.0) < 1e-9 && std::abs (placeB.rate - 1.0) < 1e-12);
    CHECK (followB.start == 0.0 && std::abs (followB.end - 6.0) < 1e-9 && followB.rate == probe.lengthRatioB());
    // Over A only (B placed from 7 s): the mix makes no difference.
    {
        gss::InstrumentSettings half = placed, none = placed;
        half.mixB = 0.5f;
        half.grains.startSec = 2.0;
        none.mixB = 0.0f;
        none.grains.startSec = 2.0;
        CHECK (play (&b, half) == play (&b, none));
    }
    // Over B only (A ends at 6 s, B from 7 s): every grain from B, whatever the mix; it sounds.
    {
        gss::InstrumentSettings half = placed, all = placed;
        half.mixB = 0.5f;
        half.grains.startSec = 8.0;
        all.mixB = 1.0f;
        all.grains.startSec = 8.0;
        const auto x = play (&b, half), y = play (&b, all);
        double power = 0.0;
        for (float v : x)
            power += static_cast<double> (v) * v;
        std::printf ("  tracks: over B only, mix 50 %% and 100 %% %s; power %.3f\n", x == y ? "the same" : "DIFFERENT", power);
        CHECK (x == y && power > 1.0);
    }
    // Over both (B moved onto A): the mix applies.
    {
        gss::InstrumentSettings both = base;
        both.clips[1] = { 1.0, -1.0, 0.0, -1.0, false };
        both.grains.startSec = 2.0;
        gss::InstrumentSettings other = both;
        both.mixB = 0.0f;
        other.mixB = 1.0f;
        CHECK (play (&b, both) != play (&b, other));
    }
}

// Per-grain glitches (2026-11-09, Glitch.h; ARCHITECTURE §12.13): ratchet, crush and zip on a 1 kHz
// tone's grains, then through the instrument (grains and tiles, the attacks).
void testGlitches()
{
    const int sr = 48000;
    // The zip's reading, against a numerical integral (scipy quad).
    const double up = gss::glitch::zipIntegral (19.0, 1.0), down = gss::glitch::zipIntegral (-19.0, 1.0), part = gss::glitch::zipIntegral (7.0, 0.3);
    std::printf ("  glitches, the zip's reading: +19 st %.5f (1.61339), -19 st %.5f (0.69019), +7 st to 0.3 %.5f (0.30692)\n", up, down, part);
    CHECK (std::abs (up - 1.6133904) < 1e-4 && std::abs (down - 0.6901907) < 1e-4 && std::abs (part - 0.3069222) < 1e-4);

    const std::size_t n = std::size_t { 1 } << 18;
    std::vector<float> tone (n);
    for (std::size_t i = 0; i < n; ++i)
        tone[i] = static_cast<float> (0.5 * std::sin (6.283185307179586 * 1000.0 * static_cast<double> (i) / sr));
    gss::GrainSource src;
    src.ring[0] = src.ring[1] = tone.data();
    src.mask = n - 1;
    src.validFrom = 0;
    src.readyEnd = static_cast<std::int64_t> (n);
    const gss::GrainSource sources[2] { src, gss::GrainSource {} };  // (the second: no ring, no grains)
    gss::GrainSettings base;
    base.startSec = 2.0;  // (history behind the playhead for the zip to read back into)
    base.speed = 0.0;
    base.lengthScale = 4.0;  // (120 ms grains)
    const auto grains = [&] (const gss::GrainSettings& s, const gss::GrainGlitch& g, const gss::GrainGlitch& other, int& displaced) {
        gss::GrainEngine e;
        e.prepare (sr, 2);
        e.start (s, 9, 2);
        e.setBeat (0.5);
        e.setGlitch (0, g);
        e.setGlitch (1, other);
        const int total = 12 * sr;  // (long enough that the grains' count settles: levels within some 0.3 dB)
        std::vector<float> l (static_cast<std::size_t> (total)), r (l.size());
        for (int at = 0; at < total; at += 256)
            e.render (sources, l.data() + at, r.data() + at, std::min (256, total - at));
        displaced = e.displacedGrains();
        return std::pair<std::vector<float>, std::vector<float>> { l, r };
    };
    // Power in a band (Hz) of the left channel's 65536 samples from 1.5 s, and in all of it (dB).
    const auto bandDb = [sr] (const std::vector<float>& x, double lo, double hi) {
        const int n2 = 65536;
        gss::dsp::RealFft fft (n2);
        std::vector<float> frame (static_cast<std::size_t> (n2));
        const auto at = static_cast<std::size_t> (1.5 * sr);
        for (int i = 0; i < n2; ++i)
            frame[static_cast<std::size_t> (i)] = x[at + static_cast<std::size_t> (i)] * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * i / n2));
        std::vector<std::complex<float>> spec (static_cast<std::size_t> (fft.numBins()));
        fft.forward (frame.data(), spec.data());
        double sum = 0.0;
        for (std::size_t b = 0; b < spec.size(); ++b)
            if (const double hz = static_cast<double> (b) * sr / n2; hz >= lo && hz < hi)
                sum += std::norm (spec[b]);
        return 10.0 * std::log10 (sum + 1e-30);
    };
    const auto levelDb = [sr] (const std::vector<float>& x) {
        double s = 0.0;
        for (std::size_t i = static_cast<std::size_t> (sr); i < static_cast<std::size_t> (11 * sr); ++i)
            s += static_cast<double> (x[i]) * x[i];
        return 10.0 * std::log10 (s / (10.0 * sr) + 1e-30);
    };
    gss::GrainGlitch all;
    all.ratchet = all.crush = all.zip = 1.0f;
    int d0 = 0, d1 = 0, d2 = 0, d3 = 0;
    const auto plain = grains (base, {}, {}, d0);
    // A glitch on the other source (its own draws) leaves this one's grains as they were.
    const auto beside = grains (base, {}, all, d1);
    gss::GrainGlitch crushOnly;
    crushOnly.crush = 1.0f;
    const auto crushed = grains (base, crushOnly, {}, d2);
    gss::GrainGlitch zipOnly;
    zipOnly.zip = 1.0f;
    const auto zipped = grains (base, zipOnly, {}, d3);
    const double plainHigh = bandDb (plain.first, 6000.0, 24000.0), crushHigh = bandDb (crushed.first, 6000.0, 24000.0);
    const double zipAll = bandDb (zipped.first, 20.0, 24000.0);
    const double zipUp = bandDb (zipped.first, 1200.0, 24000.0) - zipAll, zipDown = bandDb (zipped.first, 20.0, 830.0) - zipAll,
                 zipOn = bandDb (zipped.first, 830.0, 1200.0) - zipAll;
    std::printf ("  glitches on 1 kHz grains: a glitch on another source %s; crush above 6 kHz %+.1f dB, level %+.1f dB; zip up %.0f %%, down %.0f %%, "
                 "on the tone %.0f %%, level %+.1f dB; grains moved %d\n",
                 beside == plain ? "leaves them as they were" : "CHANGES THEM", crushHigh - plainHigh, levelDb (crushed.first) - levelDb (plain.first),
                 100.0 * std::pow (10.0, zipUp / 10.0), 100.0 * std::pow (10.0, zipDown / 10.0), 100.0 * std::pow (10.0, zipOn / 10.0),
                 levelDb (zipped.first) - levelDb (plain.first), d0 + d1 + d2 + d3);
    CHECK (beside == plain);
    CHECK (crushHigh > plainHigh + 20.0 && std::abs (levelDb (crushed.first) - levelDb (plain.first)) < 3.0);
    CHECK (zipUp > -10.0 * std::log10 (1.0 / 0.2) && zipDown > -10.0 * std::log10 (1.0 / 0.2) && zipOn < -10.0 * std::log10 (2.0));
    CHECK (std::abs (levelDb (zipped.first) - levelDb (plain.first)) < 1.5);
    CHECK (d0 + d1 + d2 + d3 == 0);

    // Ratchet, every grain, grains far apart (evenly, 1.2 s): each a piece again and again on 1/32
    // (62.5 ms at 120 BPM) or 1/64 notes, 2 .. 8 times, each 0.88 of the last (-1.11 dB), all
    // within 0.6 s.
    gss::GrainSettings sparse = base;
    sparse.overlap = 0.1f;
    sparse.onsetJitter = 0.0f;
    sparse.lengthJitter = 0.0f;
    gss::GrainGlitch ratchetOnly;
    ratchetOnly.ratchet = 1.0f;
    int d4 = 0;
    const auto ratcheted = grains (sparse, ratchetOnly, {}, d4);
    const int win = sr / 1000;
    std::vector<double> env;
    for (std::size_t i = 0; i + static_cast<std::size_t> (win) <= ratcheted.first.size(); i += static_cast<std::size_t> (win))
    {
        double e = 0.0;
        for (int j = 0; j < win; ++j)
            e += static_cast<double> (ratcheted.first[i + static_cast<std::size_t> (j)]) * ratcheted.first[i + static_cast<std::size_t> (j)]
               + static_cast<double> (ratcheted.second[i + static_cast<std::size_t> (j)]) * ratcheted.second[i + static_cast<std::size_t> (j)];
        env.push_back (e / win);
    }
    const double top = *std::max_element (env.begin(), env.end());
    std::vector<std::vector<std::pair<int, double>>> events;  // per event: each piece's onset (ms) and its loudest (power)
    bool quiet = true;
    for (int i = 0; i < static_cast<int> (env.size()); ++i)
    {
        const double e = env[static_cast<std::size_t> (i)];
        if (quiet && e > top * 0.01)
        {
            if (events.empty() || i - events.back().back().first > 700)
                events.emplace_back();
            events.back().emplace_back (i, e);
            quiet = false;
        }
        else if (! quiet)
        {
            events.back().back().second = std::max (events.back().back().second, e);
            if (e < top * 1e-4)
                quiet = true;
        }
    }
    bool spacing = ! events.empty(), counts = true, decays = true, within = true;
    double worstStep = 0.0;
    for (const auto& ev : events)
    {
        counts = counts && ev.size() >= 2 && ev.size() <= 8;
        within = within && ev.back().first - ev.front().first < 600;
        for (std::size_t k = 1; k < ev.size(); ++k)
        {
            const int gap = ev[k].first - ev[k - 1].first;
            spacing = spacing && (std::abs (gap - 62.5) <= 1.5 || std::abs (gap - 31.25) <= 1.5);
            const double step = 10.0 * std::log10 (ev[k].second / ev[k - 1].second);
            worstStep = std::max (worstStep, std::abs (step + 1.11));
            decays = decays && std::abs (step + 1.11) < 0.4;
        }
    }
    std::printf ("  glitches, ratchet: %zu grains, repeats %s, spaced on 1/32 or 1/64 notes %s, each -1.11 dB (worst off by %.2f dB), within 0.6 s %s, "
                 "grains moved %d\n",
                 events.size(), counts ? "2 .. 8" : "OUT OF RANGE", spacing ? "yes" : "NO", worstStep, within ? "yes" : "NO", d4);
    CHECK (events.size() >= 2 && counts && spacing && decays && within && d4 == 0);

    // Jump (recent): a grain reads up to 1.5 s back from where it would, never before where the
    // note's grains began, sitting anywhere left to right; none without; the same whatever the block
    // size; nothing moved. (The playhead from 1 s at speed 1; the particles say where each read.)
    {
        struct Reads final : gss::ParticleSink
        {
            const gss::GrainEngine* engine = nullptr;
            std::vector<std::pair<double, double>> at;  // (output second, around the onset; source second read from)
            void add (const gss::Particle& p) noexcept override
            {
                at.emplace_back (static_cast<double> (engine->outputPosition()) / 48000.0, static_cast<double> (p.sourceSec));
            }
        };
        const auto jumpRun = [&] (const gss::GrainGlitch& g, int blockSize, Reads* reads, int& moved) {
            gss::GrainEngine e;
            e.prepare (sr, 1);
            gss::GrainSettings s = base;
            s.startSec = 1.0;
            s.speed = 1.0;
            e.start (s, 11, 1);
            e.setGlitch (0, g);
            e.setJumpRoom (0, 10.0);
            if (reads != nullptr)
            {
                reads->engine = &e;
                e.setParticleSink (reads);
            }
            const int total = 3 * sr;
            std::vector<float> l (static_cast<std::size_t> (total)), r (l.size());
            for (int k = 0; k < total; k += blockSize)
                e.render (sources, l.data() + k, r.data() + k, std::min (blockSize, total - k));
            moved = e.displacedGrains();
            return l;
        };
        gss::GrainGlitch jumpOnly;
        jumpOnly.jump = 1.0f;
        Reads none, jumps;
        int m0 = 0, m1 = 0, m2 = 0, m3 = 0;
        jumpRun ({}, 256, &none, m0);
        jumpRun (jumpOnly, 256, &jumps, m1);
        Reads at64, at512;  // (where each grain reads: the same whatever the block size)
        jumpRun (jumpOnly, 64, &at64, m2);
        jumpRun (jumpOnly, 512, &at512, m3);
        bool alike = at64.at.size() == at512.at.size() && at64.at.size() == jumps.at.size();
        for (std::size_t i = 0; alike && i < at64.at.size(); ++i)
            alike = at64.at[i].second == at512.at[i].second && at64.at[i].second == jumps.at[i].second;
        // How far back of an untouched grain's earliest read (the playhead less the spray: 0.15 s).
        const auto backOf = [] (const std::pair<double, double>& q) { return (1.0 + q.first - 0.15) - q.second; };
        double mostBackNone = -1e9, mostBack = -1e9, earliest = 1e9;
        for (const auto& q : none.at)
            if (q.first > 0.02)
                mostBackNone = std::max (mostBackNone, backOf (q));
        for (const auto& q : jumps.at)
        {
            mostBack = std::max (mostBack, backOf (q));
            earliest = std::min (earliest, q.second);
        }
        std::printf ("  glitches, jump: back of an untouched grain's read at most %.2f s without, %.2f s with (1.5 at most); earliest read %.2f s (the note's "
                     "grains began at 0.71: the pre-roll, the spray); where each reads alike at 64-, 256- and 512-sample blocks %s; grains moved %d\n",
                     mostBackNone, mostBack, earliest, alike ? "yes" : "NO", m0 + m1 + m2 + m3);
        CHECK (mostBackNone < 0.03 && mostBack > 1.0 && mostBack < 1.5 + 0.03 && earliest > 0.706 - 0.02);
        CHECK (alike && m0 + m1 + m2 + m3 == 0);
    }

    // (batch 4) In key: the zip runs on the scale (A4 in A major: its steps up and down, not between);
    // the crush folds onto the note's harmonics whatever the note (220 .. 392 Hz).
    {
        const auto keyRun = [&] (const std::vector<float>& ring, double hz, const gss::GrainGlitch& g) {
            gss::GrainSource s2 = src;
            s2.ring[0] = s2.ring[1] = ring.data();
            gss::GrainEngine e;
            e.prepare (sr, 1);
            e.start (base, 13, 1);
            const float down[] { 0.0f, -1.0f, -3.0f, -5.0f, -7.0f, -8.0f, -10.0f, -12.0f }, up[] { 0.0f, 2.0f, 4.0f, 5.0f, 7.0f, 9.0f, 11.0f, 12.0f };
            e.setFallSteps (down);
            e.setRiseSteps (up);
            e.setNoteHz (hz);
            e.setGlitch (0, g);
            const int total = 6 * sr;
            std::vector<float> l (static_cast<std::size_t> (total)), r (l.size());
            for (int at = 0; at < total; at += 256)
                e.render (&s2, l.data() + at, r.data() + at, std::min (256, total - at));
            return l;
        };
        const auto toneAt = [&] (double hz) {
            std::vector<float> v (n);
            for (std::size_t i = 0; i < n; ++i)
                v[i] = static_cast<float> (0.5 * std::sin (6.283185307179586 * hz * static_cast<double> (i) / sr));
            return v;
        };
        // Power near hz (a 65536-point spectrum of the left channel from 1.5 s), over all.
        const auto share = [sr] (const std::vector<float>& x, double lo, double hi) {
            const int n2 = 65536;
            gss::dsp::RealFft fft (n2);
            std::vector<float> frame (static_cast<std::size_t> (n2));
            const auto at = static_cast<std::size_t> (1.5 * sr);
            for (int i = 0; i < n2; ++i)
                frame[static_cast<std::size_t> (i)] = x[at + static_cast<std::size_t> (i)] * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * i / n2));
            std::vector<std::complex<float>> spec (static_cast<std::size_t> (fft.numBins()));
            fft.forward (frame.data(), spec.data());
            double in = 0.0, all = 0.0;
            for (std::size_t b = 0; b < spec.size(); ++b)
            {
                const double hz = static_cast<double> (b) * sr / n2, p = std::norm (spec[b]);
                all += p;
                if (hz >= lo && hz < hi)
                    in += p;
            }
            return in / std::max (all, 1e-30);
        };
        const auto a4 = toneAt (440.0);
        gss::GrainGlitch runs;
        runs.zip = 1.0f;
        runs.zipInKey = true;
        const auto ran = keyRun (a4, 440.0, runs);
        double on = 0.0, off = 0.0;
        for (int semi = -12; semi <= 12; ++semi)
        {
            const double hz = 440.0 * std::pow (2.0, semi / 12.0);
            const double near = share (ran, hz * std::pow (2.0, -0.3 / 12.0), hz * std::pow (2.0, 0.3 / 12.0));
            const int pc = ((9 + semi) % 12 + 12) % 12;
            (pc == 9 || pc == 11 || pc == 1 || pc == 2 || pc == 4 || pc == 6 || pc == 8 ? on : off) += near;
        }
        gss::GrainGlitch keyCrush;
        keyCrush.crush = 1.0f;
        keyCrush.crushInKey = true;
        double worst = 1.0, freeBest = 0.0;
        for (const double hz : { 220.0, 246.94, 277.18, 329.63, 392.0 })
        {
            const auto t = toneAt (hz);
            const auto onHarmonics = [&] (const std::vector<float>& x) {
                double sum = 0.0;
                for (int h = 3; h * hz < 5000.0; ++h)
                    sum += share (x, h * hz - 12.0, h * hz + 12.0);
                return sum / std::max (share (x, 500.0, 5000.0), 1e-30);
            };
            worst = std::min (worst, onHarmonics (keyRun (t, hz, keyCrush)));
            freeBest = std::max (freeBest, onHarmonics (keyRun (t, hz, crushOnly)));
        }
        std::printf ("  glitches in key: the zip's runs on A major's notes %.1f times what lies between; the crush's folds on the note's harmonics "
                     "(500 Hz .. 5 kHz) at least %.0f %% (free at most %.0f %%)\n",
                     on / std::max (off, 1e-30), 100.0 * worst, 100.0 * freeBest);
        CHECK (on > 2.5 * off);  // (steps of 16 .. 54 ms spread onto their neighbours: the prototype's too)
        CHECK (worst > 0.6 && worst > freeBest + 0.2);
    }

    // (review, 2026-11-09) Crush on a plain buffer (the attacks' PCM, read in place): its held reads
    // stay inside it, forwards and backwards, at its start and at its end (what lies past its end is
    // NaN: a read there would show).
    {
        const int len = sr / 10;
        std::vector<float> pcm (static_cast<std::size_t> (len + 8192), std::numeric_limits<float>::quiet_NaN());
        for (int i = 0; i < len; ++i)
            pcm[static_cast<std::size_t> (i)] = tone[static_cast<std::size_t> (i)];
        gss::GrainSource plainBuffer;
        plainBuffer.ring[0] = plainBuffer.ring[1] = pcm.data();
        plainBuffer.mask = gss::GrainSource::linearMask;
        plainBuffer.linearLength = len;
        bool finite = true;
        int heard = 0;
        for (const double at : { 0.0, static_cast<double> (len) / sr })
        {
            gss::GrainEngine e;
            e.prepare (sr, 1);
            gss::GrainSettings b;
            b.startSec = at;
            b.speed = 0.0;
            b.spraySec = 0.05;
            b.reverseProbability = 0.5f;
            e.start (b, 3, 1);
            e.setGlitchAll (crushOnly);
            std::vector<float> l (static_cast<std::size_t> (sr)), r (l.size());
            for (int k = 0; k < sr; k += 256)
                e.render (&plainBuffer, l.data() + k, r.data() + k, std::min (256, sr - k));
            for (std::size_t i = 0; i < l.size(); ++i)
            {
                finite = finite && std::isfinite (l[i]) && std::isfinite (r[i]);
                heard += std::abs (l[i]) > 1e-4f ? 1 : 0;
            }
        }
        std::printf ("  glitches, crush on a plain buffer at its start and end: reads inside it %s (%d samples heard)\n", finite ? "yes" : "NO", heard);
        CHECK (finite && heard > sr / 10);
    }
    // ... a zip with little behind the playhead (0.25 s in): given up, nothing moved; the pool,
    // shortest grains at overlap 16, every grain ratcheted and zipped: never full.
    {
        gss::GrainSettings early = base;
        early.startSec = 0.25;  // (untouched grains fit: spray 0.15 s, half a grain; a zip up reads back up to 0.48 s)
        int dz = 0;
        const auto little = grains (early, zipOnly, {}, dz);
        bool finite = true;
        for (float v : little.first)
            finite = finite && std::isfinite (v);
        gss::GrainEngine e;
        e.prepare (sr, 1);
        gss::GrainSettings dense = base;
        dense.overlap = 16.0f;
        dense.lengthScale = 0.25f;
        e.start (dense, 5, 1);
        gss::GrainGlitch both;
        both.ratchet = both.zip = 1.0f;
        e.setGlitchAll (both);
        std::vector<float> l (static_cast<std::size_t> (2 * sr)), r (l.size());
        for (int k = 0; k < 2 * sr; k += 256)
            e.render (&src, l.data() + k, r.data() + k, std::min (256, 2 * sr - k));
        std::printf ("  glitches, a zip with little history: %s, grains moved %d; the pool at overlap 16, 7.5 ms grains: %d dropped\n",
                     finite && levelDb (little.first) > -60.0 ? "plays" : "SILENT OR NOT FINITE", dz, e.droppedGrains());
        CHECK (finite && levelDb (little.first) > -60.0 && dz == 0);
        CHECK (e.droppedGrains() == 0);
    }

    // Through the instrument: at shape 0.3 each glitch changes the sound and no grain is moved;
    // chances 0 (the attacks' switch on) as the default; at 0.8 (tiles alone) the glitches change
    // nothing; the attacks ratcheted only with their switch.
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 3.0);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    int moved = 0;
    const auto play = [&] (float shape, const gss::GrainGlitch& g, bool attacks) {
        gss::Instrument inst;
        inst.prepare (asset, layouts, nullptr, 256);
        gss::InstrumentSettings s;
        s.grains.shape = shape;
        s.grains.startSec = 1.0;
        s.glitches.fill (g);
        s.glitchAttacks = attacks;
        s.beatSec = 0.6;
        inst.setSettings (s);
        inst.setOffline (true);
        auto out = playPhrase (inst, { { 60, 0, 0.0, 1.2 } }, sr, 1.5, 256);
        moved += inst.stats().displacedGrains;
        return out;
    };
    gss::GrainGlitch half;
    half.ratchet = half.crush = half.zip = 0.5f;
    for (float shape : { 0.3f, 0.8f })
    {
        const auto dry = play (shape, {}, false), leftovers = play (shape, {}, true);
        gss::GrainGlitch jumps;
        jumps.jump = 1.0f;
        const auto r = play (shape, ratchetOnly, false), c = play (shape, crushOnly, false), z = play (shape, zipOnly, false), mixed = play (shape, half, false);
        const auto j = play (shape, jumps, false);
        const bool changes = r != dry && c != dry && z != dry && mixed != dry && j != dry;
        const bool same = r == dry && c == dry && z == dry && mixed == dry && j == dry;
        std::printf ("  glitches through the instrument (shape %.1f): chances 0 with the attacks' switch %s; each glitch %s\n", static_cast<double> (shape),
                     leftovers == dry ? "as the default" : "CHANGED", changes ? "changes the sound" : same ? "changes nothing" : "changes some");
        CHECK (leftovers == dry);
        CHECK (shape < 0.5f ? changes : same);
    }
    CHECK (moved == 0);
    // (review) The glitches start a note's streams earlier: its material (here a stretch) stays on.
    const auto withStretch = [&] (const gss::GrainGlitch& g) {
        gss::Instrument inst;
        inst.prepare (asset, layouts, nullptr, 256);
        gss::InstrumentSettings s;
        s.grains.shape = 0.3f;
        s.grains.startSec = 1.0;
        s.glitches.fill (g);
        for (auto& m : s.materials)
            m.stretch = 0.6f;
        inst.setSettings (s);
        inst.setOffline (true);
        return playPhrase (inst, { { 60, 0, 0.0, 1.2 } }, sr, 1.5, 256);
    };
    const auto zippedOnly = play (0.3f, zipOnly, false), zippedStretched = withStretch (zipOnly);
    std::printf ("  glitches with a stretch: the stretch %s\n", zippedStretched != zippedOnly ? "kept" : "LOST");
    CHECK (zippedStretched != zippedOnly);
    // (review) Jump on a long note (7 s), every grain, a wide spray and long grains, then faster, wider
    // and longer half way: the room follows (nothing moved); sub-bands too (0.5).
    {
        const gss::SlotAsset longAsset = arpeggioNoiseAsset (sr, 14.0);
        gss::TimeBandLayoutTable longLayouts;
        longLayouts.build (sr, longAsset.fftSize, gss::timeBandSemitones (0.6f));
        int movedLong = 0;
        for (const float shape : { 0.3f, 0.5f })
        {
            gss::Instrument inst;
            inst.prepare (longAsset, longLayouts, nullptr, 256);
            gss::InstrumentSettings s;
            s.grains.shape = shape;
            s.grains.startSec = 1.0;
            s.grains.spraySec = 0.3;
            s.grains.lengthScale = 2.0f;
            gss::GrainGlitch everyGrain;
            everyGrain.jump = 1.0f;
            s.glitches.fill (everyGrain);
            inst.setSettings (s);
            inst.setOffline (true);
            const int total = 7 * sr;
            std::vector<float> l (static_cast<std::size_t> (total)), r (l.size());
            inst.noteOn (60, 0, 1.0f, 0);
            for (int at = 0; at < total; at += 256)
            {
                if (at == 3 * sr - (3 * sr) % 256)
                {
                    s.grains.speed = 1.6;
                    s.grains.spraySec = 0.4;
                    s.grains.lengthScale = 3.0f;
                    inst.setSettings (s);
                }
                inst.render (l.data() + at, r.data() + at, std::min (256, total - at));
            }
            movedLong += inst.stats().displacedGrains;
        }
        std::printf ("  glitches, jump on a long note changed half way (shapes 0.3, 0.5): grains moved %d\n", movedLong);
        CHECK (movedLong == 0);
    }
    // (2026-11-09) A glitch switched on while the note sounds: from then on (not the next note).
    {
        const auto liveRun = [&] (bool change) {
            gss::Instrument inst;
            inst.prepare (asset, layouts, nullptr, 256);
            gss::InstrumentSettings s;
            s.grains.shape = 0.3f;
            s.grains.startSec = 1.0;
            inst.setSettings (s);
            inst.setOffline (true);
            const int total = 3 * sr / 2;
            std::vector<float> l (static_cast<std::size_t> (total)), r (l.size());
            inst.noteOn (60, 0, 1.0f, 0);
            for (int at = 0; at < total; at += 256)
            {
                if (change && at == 256 * 100)
                {
                    s.glitches.fill (crushOnly);
                    inst.setSettings (s);
                }
                inst.render (l.data() + at, r.data() + at, std::min (256, total - at));
            }
            return l;
        };
        const auto still = liveRun (false), changed = liveRun (true);
        const bool before = std::equal (still.begin(), still.begin() + 256 * 100, changed.begin());
        const bool after = ! std::equal (still.begin() + 256 * 100, still.end(), changed.begin() + 256 * 100);
        std::printf ("  glitches switched on while a note sounds: as before until then %s, changed from then %s\n", before ? "yes" : "NO", after ? "yes" : "NO");
        CHECK (before && after);
    }
    // The attacks (a sample with attacks: gated tones): ratcheted only with their switch.
    std::vector<float> gl, gr;
    gatedTones (sr, 6.0, 2.0, gl, gr);
    const gss::SlotAsset withAttacks = twoLayerAsset (gl, gr, sr, true);
    gss::TimeBandLayoutTable twoLayouts;
    twoLayouts.build (sr, withAttacks.fftSize, gss::timeBandSemitones (0.6f));
    const auto attacksPlayed = [&] (bool attacks) {
        gss::Instrument inst;
        inst.prepare (withAttacks, twoLayouts, nullptr, 256);
        gss::InstrumentSettings s;
        s.grains.shape = 0.3f;
        s.grains.startSec = 1.8;
        s.glitches.fill (all);
        s.glitchAttacks = attacks;
        inst.setSettings (s);
        inst.setOffline (true);
        return playPhrase (inst, { { 60, 0, 0.0, 1.0 } }, sr, 1.5, 256);
    };
    const auto bodyOnly = attacksPlayed (false), withThem = attacksPlayed (true);
    bool finiteAttacks = true;
    for (float v : withThem)
        finiteAttacks = finiteAttacks && std::isfinite (v);
    std::printf ("  glitches, the attacks: ratcheted and crushed with their switch %s\n", withThem != bodyOnly && finiteAttacks ? "yes" : "NO");
    CHECK (withThem != bodyOnly && finiteAttacks);
}

// The well's modes (2026-11-09, ARCHITECTURE §12.15): 1 kHz grains (120 ms) at the well; the sink as
// it was; the black hole lower, as loud as without (its energy kept), its lowest octave and more
// heard; the fall in key on the scale's notes; the tiles (0.9) as the sink; nothing moved.
// The grains' work (2026-11-18, ARCHITECTURE 13.36): the grain-samples rendered, counted as they are
// rendered, all of them and by the way they are rendered. A source's grains sound `overlap` at a
// time; a zipped grain as long as its life against its length; a ratchet's piece once per repeat.
void testGrainWork()
{
    const int sr = 48000;
    const std::size_t n = std::size_t { 1 } << 18;
    std::vector<float> tone (n);
    for (std::size_t i = 0; i < n; ++i)
        tone[i] = static_cast<float> (0.5 * std::sin (6.283185307179586 * 1000.0 * static_cast<double> (i) / sr));
    gss::GrainSource src;
    src.ring[0] = src.ring[1] = tone.data();
    src.mask = n - 1;
    src.validFrom = 0;
    src.readyEnd = static_cast<std::int64_t> (n);
    gss::GrainSettings s;
    s.startSec = 2.0;
    s.speed = 0.0;
    s.lengthScale = 0.5f;
    s.overlap = 4.0f;
    const int total = 12 * sr;
    struct Run
    {
        gss::GrainEngine::Work work;
        double seconds = 0.0;  // a grain's nominal length
        double most = 0.0;     // the most grains in the pool at a block's end
    };
    const auto run = [&] (const gss::GrainGlitch& g, int block) {
        gss::GrainEngine e;
        e.prepare (sr, 1);
        e.start (s, 9, 1);
        e.setBeat (0.5);
        e.setGlitch (0, g);
        std::vector<float> l (static_cast<std::size_t> (total)), r (l.size());
        Run out;
        for (int at = 0; at < total; at += block)
        {
            e.render (&src, l.data() + at, r.data() + at, std::min (block, total - at));
            out.most = std::max (out.most, static_cast<double> (e.activeGrains()));
        }
        out.work = e.work();
        out.seconds = e.grainSeconds();
        CHECK (e.droppedGrains() == 0 && e.displacedGrains() == 0);
        return out;
    };
    gss::GrainGlitch crushOnly, zipOnly, ratchetOnly;
    crushOnly.crush = 1.0f;
    zipOnly.zip = 1.0f;
    ratchetOnly.ratchet = 1.0f;
    const Run plain = run ({}, 256), plainSmall = run ({}, 37), crushed = run (crushOnly, 256), zipped = run (zipOnly, 256), ratcheted = run (ratchetOnly, 256);
    const auto atOnce = [total] (const Run& x) { return static_cast<double> (x.work.samples) / total; };
    const double zipLonger = gss::glitch::zipShortestSec / plain.seconds;  // (every grain shorter than the zip's shortest life: as long as that)
    std::printf ("  the grains' work, overlap %.0f, %.1f ms grains: plain %.2f sounding at a time (blocks of 37: %.2f); crushed %.2f, all of them counted "
                 "crushed: %s; zipped %.2f (x %.2f, its life against its length: x %.2f), all of them bent: %s; ratcheted %.2f (x %.2f: 2 .. 8 pieces)\n",
                 static_cast<double> (s.overlap), 1000.0 * plain.seconds, atOnce (plain), atOnce (plainSmall), atOnce (crushed),
                 crushed.work.crushed == crushed.work.samples ? "yes" : "NO", atOnce (zipped), atOnce (zipped) / atOnce (plain), zipLonger,
                 zipped.work.bent == zipped.work.samples ? "yes" : "NO", atOnce (ratcheted), atOnce (ratcheted) / atOnce (plain));
    // Plain grains: `overlap` of them at a time (Poisson: a few per cent), whatever the block size; none counted crushed, bent or through the matrix.
    CHECK (std::abs (atOnce (plain) / s.overlap - 1.0) < 0.08);
    CHECK (plainSmall.work.samples == plain.work.samples);
    CHECK (plain.work.crushed == 0 && plain.work.bent == 0 && plain.work.stepped == 0 && plain.work.matrix == 0);
    // Crushed: as many grain-samples (its own draws move the grains after it a little), every one of them the crushed way.
    CHECK (std::abs (atOnce (crushed) / atOnce (plain) - 1.0) < 0.05 && crushed.work.crushed == crushed.work.samples && crushed.work.bent == 0);
    // Zipped: each as long as the zip's shortest life; every one bent (and so stepped, through the matrix).
    CHECK (std::abs (atOnce (zipped) / atOnce (plain) / zipLonger - 1.0) < 0.08);
    CHECK (zipped.work.bent == zipped.work.samples && zipped.work.stepped == zipped.work.samples && zipped.work.matrix == zipped.work.samples
           && zipped.work.crushed == 0);
    // Ratcheted: its piece (the grain itself here: shorter than 60 ms and than the step) 2 .. 8 times.
    CHECK (atOnce (ratcheted) / atOnce (plain) > 2.0 && atOnce (ratcheted) / atOnce (plain) < 8.0 && ratcheted.work.bent == 0);
    // The pool holds a ratcheted or zipped grain for its whole life.
    CHECK (plain.most < zipped.most && plain.most < ratcheted.most);
}

// The grains' work ceiling (2026-11-18, ARCHITECTURE 13.36): how much grain work may sound at a time,
// in units of one plain grain-sample. What the settings ask for (wantedWork) is worked out from
// them; past the ceiling each grain is kept with the chance ceiling / wanted, louder by as much in
// power. Below it nothing is drawn and nothing changes.
void testGrainCeiling()
{
    const int sr = 48000, numSources = 6;
    const std::size_t n = std::size_t { 1 } << 18;
    std::vector<float> noise (n);
    std::mt19937 rng (5);
    std::uniform_real_distribution<float> uni (-0.5f, 0.5f);
    for (auto& v : noise)
        v = uni (rng);
    gss::GrainSource src;
    src.ring[0] = src.ring[1] = noise.data();
    src.mask = n - 1;
    src.validFrom = 0;
    src.readyEnd = static_cast<std::int64_t> (n);
    const std::vector<gss::GrainSource> sources (static_cast<std::size_t> (numSources), src);
    gss::GrainSettings s;
    s.startSec = 2.5;
    s.speed = 0.0;
    s.spraySec = 0.5;  // (grains reading different samples: their powers add)
    s.lengthScale = 0.5f;
    s.overlap = 8.0f;
    const int total = 12 * sr, window = sr / 20;
    struct Run
    {
        std::vector<float> left;
        gss::GrainEngine::Work work;
        double wanted = 0.0, keep = 1.0, most = 0.0;  // (most: the most work over 50 ms, units at a time)
    };
    // A note of 12 s; `later` (if on) takes the glitches' place from 3 s on.
    const auto run = [&] (const gss::GrainGlitch& g, double ceiling, int block, const gss::GrainGlitch& later = {}) {
        gss::GrainEngine e;
        e.prepare (sr, 16 * numSources);  // (a pool with room for the long lives: the pool's own guard out of the way)
        e.start (s, 21, numSources);
        e.setBeat (0.5);
        e.setGlitchAll (g);
        e.setWorkCeiling (ceiling);
        Run out;
        out.left.resize (static_cast<std::size_t> (total));
        std::vector<float> right (out.left.size());
        double windowBegan = 0.0;
        int nextWindow = window;
        for (int at = 0; at < total;)
        {
            const int count = std::min ({ block, total - at, nextWindow - at });
            if (later.on() && at == 3 * sr)
                e.setGlitchAll (later);
            e.render (sources.data(), out.left.data() + at, right.data() + at, count);
            at += count;
            if (at == nextWindow)
            {
                const double units = gss::GrainEngine::workUnits (e.work());
                if (at > sr)
                    out.most = std::max (out.most, (units - windowBegan) / window);
                windowBegan = units;
                nextWindow += window;
            }
        }
        out.work = e.work();
        out.wanted = e.wantedWork();
        out.keep = e.keepChance();
        CHECK (e.droppedGrains() == 0 && e.displacedGrains() == 0);
        return out;
    };
    const auto atOnce = [total] (const Run& x) { return gss::GrainEngine::workUnits (x.work) / total; };
    const auto levelDb = [sr] (const std::vector<float>& x, int fromSec, int toSec) {
        double sum = 0.0;
        for (std::size_t i = static_cast<std::size_t> (fromSec * sr); i < static_cast<std::size_t> (toSec * sr); ++i)
            sum += static_cast<double> (x[i]) * x[i];
        return 10.0 * std::log10 (sum / ((toSec - fromSec) * sr) + 1e-30);
    };
    gss::GrainGlitch none, crushOnly, zipOnly, ratchetOnly, mixed;
    crushOnly.crush = 1.0f;
    zipOnly.zip = 1.0f;
    ratchetOnly.ratchet = 1.0f;
    mixed.ratchet = 0.6f;  // (the tester's, 2026-11-17: every master at 200 %)
    mixed.crush = 0.8f;
    mixed.zip = 0.9f;
    mixed.jump = 0.7f;

    // Without a ceiling, and with one above what is wanted: the same samples.
    const Run plain = run (none, 0.0, 256);
    const Run plainUnder = run (none, 1.02 * plain.wanted, 256), plainFar = run (none, 1e9, 256);
    CHECK (plainUnder.left == plain.left && plainFar.left == plain.left && plainUnder.work.thinned == 0 && plainUnder.keep == 1.0);

    struct Case
    {
        const char* name;
        gss::GrainGlitch glitch;
    };
    for (const Case& c : { Case { "plain", none }, Case { "crush", crushOnly }, Case { "zip", zipOnly }, Case { "ratchet", ratchetOnly }, Case { "mixed", mixed } })
    {
        // What the settings ask for against what is rendered.
        const Run free = run (c.glitch, 0.0, 256);
        const double measured = atOnce (free), ceiling = measured / 4.0;
        // A quarter of it allowed: that much rendered, as loud, the hard limit never reached.
        const Run held = run (c.glitch, ceiling, 256), heldSmall = run (c.glitch, ceiling, 37);
        const double level = levelDb (held.left, 1, 11) - levelDb (free.left, 1, 11);
        std::printf ("  the work ceiling, %s: %.0f units at a time wanted by the settings, %.0f rendered (%+.0f %%); a quarter allowed: %.0f rendered "
                     "(%.2f of the ceiling, the most over 50 ms %.2f), kept %.0f %%, %lld grains left out, %lld at the hard limit, level %+.2f dB; "
                     "blocks of 37: %s\n",
                     c.name, free.wanted, measured, 100.0 * (free.wanted / measured - 1.0), atOnce (held), atOnce (held) / ceiling, held.most / ceiling,
                     100.0 * held.keep, static_cast<long long> (held.work.thinned), static_cast<long long> (held.work.gated), level,
                     heldSmall.work.samples == held.work.samples && heldSmall.work.thinned == held.work.thinned ? "the same grains" : "OTHER GRAINS");
        CHECK (std::abs (free.wanted / measured - 1.0) < 0.1);
        CHECK (free.work.thinned == 0 && free.work.gated == 0 && free.keep == 1.0);
        // (over 50 ms: within four deviations of a cloud of the costliest grains, 4.5 units each)
        CHECK (atOnce (held) < 1.15 * ceiling && atOnce (held) > 0.85 * ceiling && held.most < ceiling + 4.0 * std::sqrt (4.5 * ceiling));
        CHECK (held.work.thinned > 0 && held.work.gated == 0 && std::abs (held.keep - ceiling / free.wanted) < 1e-9);
        CHECK (std::abs (level) < 0.75);
        // Which grains are left out follows the settings and each source's own draws: not the block size.
        CHECK (heldSmall.work.samples == held.work.samples && heldSmall.work.thinned == held.work.thinned);
    }

    // The glitches turned on in the middle of a note, a ceiling a little above the plain grains':
    // nothing changes before, and the work stays at the ceiling from the first grains after.
    const double ceiling = 1.2 * plain.wanted;
    const Run turned = run (none, ceiling, 256, mixed), turnedFree = run (none, 0.0, 256, mixed);
    const bool sameBefore = std::equal (turned.left.begin(), turned.left.begin() + 3 * sr - 512, plain.left.begin());
    std::printf ("  the work ceiling, the glitches turned on at 3 s under a ceiling of %.0f: before, %s; after, the most over 50 ms %.2f of the ceiling "
                 "(without one: %.2f), level %+.2f dB\n",
                 ceiling, sameBefore ? "the same samples" : "OTHER SAMPLES", turned.most / ceiling, turnedFree.most / ceiling,
                 levelDb (turned.left, 5, 11) - levelDb (turnedFree.left, 5, 11));
    CHECK (sameBefore && turned.most < ceiling + 4.0 * std::sqrt (4.5 * ceiling) && turnedFree.most > 3.0 * ceiling);
    CHECK (std::abs (levelDb (turned.left, 5, 11) - levelDb (turnedFree.left, 5, 11)) < 1.5);

    // (review) At the size it has in the plug-in, with grains shorter than a block (7.5 ms against
    // blocks of 512: more than a generation of grains begins within one call): the hard limit counts
    // what sounds at a time, not all that a call starts, and a note's first call its pre-roll as far
    // as it still sounds. Plain grains a little under the ceiling: as without one, whatever the
    // block; glitched ones over it: at the ceiling, none stopped at the hard limit.
    {
        const int many = 48;
        const std::vector<gss::GrainSource> wide (static_cast<std::size_t> (many), src);
        gss::GrainSettings shortGrains = s;
        shortGrains.lengthScale = 0.25f;
        shortGrains.overlap = 16.0f;
        struct Big
        {
            std::vector<float> left;
            gss::GrainEngine::Work work;
            double wanted = 0.0;
        };
        const auto big = [&] (const gss::GrainGlitch& g, double ceilingUnits, int block) {
            gss::GrainEngine e;
            e.prepare (sr, 16 * many);
            e.start (shortGrains, 33, many);
            e.setBeat (0.5);
            e.setGlitchAll (g);
            e.setWorkCeiling (ceilingUnits);
            const int length = 3 * sr;
            Big out;
            out.left.resize (static_cast<std::size_t> (length));
            std::vector<float> right (out.left.size());
            for (int at = 0; at < length; at += block)
                e.render (wide.data(), out.left.data() + at, right.data() + at, std::min (block, length - at));
            out.work = e.work();
            out.wanted = e.wantedWork();
            CHECK (e.droppedGrains() == 0);
            return out;
        };
        const Big free = big (none, 0.0, 512);
        const Big under512 = big (none, 1.02 * free.wanted, 512), under64 = big (none, 1.02 * free.wanted, 64);
        const double allowed = 1700.0;
        const Big over512 = big (mixed, allowed, 512), over64 = big (mixed, allowed, 64);
        const double atOnce512 = gss::GrainEngine::workUnits (over512.work) / (3.0 * sr);
        std::printf ("  the work ceiling at the plug-in's size, 7.5 ms grains in blocks of 512: plain grains (%.0f units) under a ceiling 2 %% above %s "
                     "(%lld stopped at the hard limit; blocks of 64: %lld); glitched (%.0f wanted) under %.0f: %.2f of the ceiling, %lld stopped at the "
                     "hard limit (blocks of 64: %lld), %s as in blocks of 64\n",
                     free.wanted, under512.left == free.left ? "as without one" : "DIFFER", static_cast<long long> (under512.work.gated),
                     static_cast<long long> (under64.work.gated), over512.wanted, allowed, atOnce512 / allowed, static_cast<long long> (over512.work.gated),
                     static_cast<long long> (over64.work.gated), over512.work.samples == over64.work.samples ? "the same grains" : "OTHER GRAINS");
        CHECK (under512.left == free.left && under512.work.gated == 0 && under64.work.gated == 0 && under512.work.thinned == 0);
        CHECK (over512.work.gated == 0 && over64.work.gated == 0 && over512.work.thinned > 0);
        CHECK (atOnce512 < 1.15 * allowed && atOnce512 > 0.85 * allowed && over512.work.samples == over64.work.samples);
    }

    // (review) What the settings ask for where grains move with the Doppler shift, or sit in the
    // well: their reads bent, as dear as a zipped grain's.
    {
        const auto moved = [&] (bool doppler, bool well) {
            gss::GrainEngine e;
            e.prepare (sr, 16 * numSources);
            e.start (s, 21, numSources);
            for (int k = 0; k < numSources; ++k)
            {
                gss::GrainMotion motion;
                motion.kind = gss::Motion::orbit;
                motion.doppler = doppler;
                e.setMotion (k, motion);
            }
            if (well)
            {
                gss::GravityWell w;
                w.amount = 1.0f;
                w.x = 0.0f;  // (at the clouds' centre)
                w.z = 0.0f;
                e.setWell (w);
            }
            const int length = 4 * sr;
            std::vector<float> l (static_cast<std::size_t> (length)), r (l.size());
            for (int at = 0; at < length; at += 256)
                e.render (sources.data(), l.data() + at, r.data() + at, 256);
            const gss::GrainEngine::Work w = e.work();
            return std::array<double, 3> { e.wantedWork(), gss::GrainEngine::workUnits (w) / length, static_cast<double> (w.bent) / std::max<std::int64_t> (1, w.samples) };
        };
        const auto orbit = moved (false, false), shifted = moved (true, false), pulled = moved (false, true);
        std::printf ("  the work ceiling, moving grains: wanted against rendered, an orbit %.0f / %.0f units; with the Doppler shift %.0f / %.0f (%.0f %% bent); "
                     "in the well %.0f / %.0f (%.0f %% bent)\n",
                     orbit[0], orbit[1], shifted[0], shifted[1], 100.0 * shifted[2], pulled[0], pulled[1], 100.0 * pulled[2]);
        CHECK (std::abs (orbit[0] / orbit[1] - 1.0) < 0.1 && orbit[2] == 0.0);
        CHECK (std::abs (shifted[0] / shifted[1] - 1.0) < 0.1 && shifted[2] > 0.9);
        CHECK (pulled[2] > 0.5 && pulled[0] / pulled[1] > 0.9 && pulled[0] / pulled[1] < 1.35);
    }
}

// ... through the instrument: one ceiling for all of it, shared by the parts sounding (a note and the
// tail of the one before); its default leaves an ordinary sound as it was.
void testGrainCeilingInstrument()
{
    const int sr = 48000;
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 3.0);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    struct Played
    {
        std::vector<float> out;
        gss::Instrument::Stats stats;
    };
    const double seconds = 3.5;
    // (ceiling < 0: the instrument's own; dense: short grains, eight at a time a source)
    const auto play = [&] (const gss::GrainGlitch& g, double ceiling, bool dense, bool twoNotes) {
        gss::Instrument inst;
        inst.prepare (asset, layouts, nullptr, 256);
        if (ceiling >= 0.0)
            inst.setGrainWorkCeiling (ceiling);
        gss::InstrumentSettings s;
        s.grains.shape = 0.3f;
        s.grains.startSec = 1.0;
        if (dense)
        {
            s.grains.overlap = 8.0f;
            s.grains.lengthScale = 0.25f;
        }
        s.glitches.fill (g);
        s.beatSec = 0.5;
        inst.setSettings (s);
        inst.setOffline (true);
        Played p;
        p.out = twoNotes ? playPhrase (inst, { { 60, 0, 0.0, 1.5 }, { 64, 0, 1.5, 3.0 } }, sr, seconds, 256)
                         : playPhrase (inst, { { 60, 0, 0.0, 3.0 } }, sr, seconds, 256);
        p.stats = inst.stats();
        return p;
    };
    const auto atOnce = [&] (const Played& p) { return p.stats.grainWorkUnits() / (3.0 * sr); };  // (over the 3 s held)
    const auto levelDb = [] (const std::vector<float>& x) {
        double sum = 0.0;
        const std::size_t from = x.size() / 7, to = 5 * x.size() / 7;
        for (std::size_t i = from; i < to; ++i)
            sum += static_cast<double> (x[i]) * x[i];
        return 10.0 * std::log10 (sum / static_cast<double> (to - from) + 1e-30);
    };
    // An ordinary sound: the default ceiling changes nothing.
    const Played plainOwn = play ({}, -1.0, false, false), plainFree = play ({}, 0.0, false, false);
    std::printf ("  the work ceiling through the instrument: an ordinary note asks for %.0f units at a time (the default ceiling: %.0f); with it %s\n",
                 atOnce (plainFree), gss::Instrument::defaultGrainWorkCeiling, plainOwn.out == plainFree.out ? "the same samples" : "OTHER SAMPLES");
    CHECK (plainOwn.out == plainFree.out && plainOwn.stats.thinnedGrains == 0 && plainOwn.stats.gatedGrains == 0 && plainOwn.stats.grainKeep == 1.0);
    CHECK (atOnce (plainFree) < 0.5 * gss::Instrument::defaultGrainWorkCeiling);

    gss::GrainGlitch mixed;
    mixed.ratchet = 0.6f;
    mixed.crush = 0.8f;
    mixed.zip = 0.9f;
    for (const bool twoNotes : { false, true })
    {
        const Played free = play (mixed, 0.0, true, twoNotes);
        const double ceiling = atOnce (free) / 3.0;
        const Played held = play (mixed, ceiling, true, twoNotes);
        const double level = levelDb (held.out) - levelDb (free.out);
        std::printf ("  the work ceiling through the instrument, dense glitched grains, %s: %.0f units at a time without one; a third allowed: %.0f "
                     "(%.2f of the ceiling), kept %.0f %% at the end, %lld grains left out, %lld at the hard limit, level %+.2f dB\n",
                     twoNotes ? "two notes (the second over the first's tail)" : "one note", atOnce (free), atOnce (held), atOnce (held) / ceiling,
                     100.0 * held.stats.grainKeep, static_cast<long long> (held.stats.thinnedGrains), static_cast<long long> (held.stats.gatedGrains), level);
        CHECK (free.stats.thinnedGrains == 0 && free.stats.gatedGrains == 0);
        CHECK (atOnce (held) < 1.2 * ceiling && atOnce (held) > 0.7 * ceiling);
        CHECK (held.stats.thinnedGrains > 0 && held.stats.gatedGrains == 0);
        CHECK (std::abs (level) < 1.5);
    }
}

// Crushed grains eight at a time (2026-11-18, ARCHITECTURE 13.36): the same held samples as the
// per-sample loop reads (its envelope and gains by eights, as any grain's: the last bits apart),
// the loop of two fours bit for bit the eight-wide one's; in key, zipped, backwards, octaves, on
// float and half-precision rings.
void testCrushedByEights()
{
    const int sr = 48000;
    const std::size_t n = std::size_t { 1 } << 18;
    std::vector<float> noise (n + 16);
    std::vector<gss::dsp::half> noise16 (n + 16);
    std::mt19937 rng (11);
    std::uniform_real_distribution<float> uni (-0.5f, 0.5f);
    for (std::size_t i = 0; i < n; ++i)
    {
        noise[i] = 0.4f * std::sin (6.283185307179586f * 440.0f * static_cast<float> (i) / sr) + 0.2f * uni (rng);
        noise16[i] = gss::dsp::floatToHalf (noise[i]);
    }
    for (std::size_t i = 0; i < 16; ++i)  // (the rings' copies of their starts)
    {
        noise[n + i] = noise[i];
        noise16[n + i] = noise16[i];
    }
    struct Case
    {
        const char* name;
        bool half, inKey, zip, octaves, backwards;
        double rate;
    };
    double worst = 0.0;
    bool foursSame = true, differs = true;
    std::int64_t crushedSamples = 0;
    for (const Case& c : { Case { "float ring", false, false, false, false, false, 1.0 }, Case { "half ring", true, false, false, false, false, 1.0 },
                           Case { "a sub-band's rate", true, false, false, false, false, 0.37 }, Case { "in key", true, true, false, false, false, 1.0 },
                           Case { "zipped", true, false, true, false, false, 1.0 }, Case { "octaves, backwards", false, false, false, true, true, 1.0 },
                           Case { "in key, zipped, a sub-band's rate", true, true, true, true, true, 0.61 } })
    {
        gss::GrainSource src;
        if (c.half)
            src.ring16[0] = src.ring16[1] = noise16.data();
        else
            src.ring[0] = src.ring[1] = noise.data();
        src.mask = n - 1;
        src.rate = c.rate;
        src.validFrom = 0;
        src.readyEnd = static_cast<std::int64_t> (n);
        gss::GrainSettings s;
        s.startSec = 2.0;
        s.speed = 0.0;
        s.spraySec = 0.3;
        s.overlap = 3.0f;
        s.octaveProbability = c.octaves ? 1.0f : 0.0f;
        s.reverseProbability = c.backwards ? 0.5f : 0.0f;
        s.balanceRandom = 0.5f;
        gss::GrainGlitch g;
        g.crush = 1.0f;
        g.crushInKey = c.inKey;
        g.zip = c.zip ? 0.5f : 0.0f;
        const int total = 3 * sr;
        // (way 0: as built; 1: per sample only; 2: the loop of two fours; 3: as built, no crush)
        const auto render = [&] (int way, std::int64_t* crushedCount = nullptr) {
            gss::GrainEngine e;
            e.prepare (sr, 8);
            e.setScalarForTests (way == 1);
            e.setFoursForTests (way == 2);
            e.start (s, 5, 1);
            e.setNoteHz (220.0);
            gss::GrainGlitch used = g;
            if (way == 3)
                used.crush = 0.0f;
            e.setGlitch (0, used);
            std::vector<float> out (static_cast<std::size_t> (2 * total));
            for (int at = 0; at < total; at += 193)
                e.render (&src, out.data() + at, out.data() + total + at, std::min (193, total - at));
            if (crushedCount != nullptr)
                *crushedCount += e.work().crushed;
            CHECK (e.displacedGrains() == 0);
            return out;
        };
        const auto fast = render (0, &crushedSamples), slow = render (1), plain = render (3);
        double peak = 0.0, apart = 0.0;
        for (std::size_t i = 0; i < fast.size(); ++i)
        {
            peak = std::max (peak, static_cast<double> (std::abs (slow[i])));
            apart = std::max (apart, static_cast<double> (std::abs (fast[i] - slow[i])));
        }
        worst = std::max (worst, apart / std::max (peak, 1e-9));
        differs = differs && fast != plain;
        if (gss::GrainEngine::foursCompiled())
            foursSame = foursSame && render (2) == fast;
        std::printf ("  crushed grains by eights, %s: from the per-sample loop's by %.1e of the peak\n", c.name, apart / std::max (peak, 1e-9));
    }
    std::printf ("  crushed grains by eights: %lld grain-samples crushed; the loop of two fours %s; the crush %s\n", static_cast<long long> (crushedSamples),
                 ! gss::GrainEngine::foursCompiled() ? "not in this build" : foursSame ? "bit for bit the eight-wide one's" : "DIFFERS",
                 differs ? "is heard in each" : "CHANGES NOTHING in one");
    CHECK (worst < 2e-6 && foursSame && differs && crushedSamples > 100000);
}

// The well's modes (2026-11-09, ARCHITECTURE §12.15): 1 kHz grains (120 ms) at the well; the sink as
// it was; the black hole lower, as loud as without (its energy kept), its lowest octave and more
// heard; the fall in key on the scale's notes; the tiles (0.9) as the sink; nothing moved.
void testWellModes()
{
    const int sr = 48000;
    const std::size_t n = std::size_t { 1 } << 18;
    std::vector<float> tone (n);
    for (std::size_t i = 0; i < n; ++i)
        tone[i] = static_cast<float> (0.5 * std::sin (6.283185307179586 * 1000.0 * static_cast<double> (i) / sr));
    gss::GrainSource src;
    src.ring[0] = src.ring[1] = tone.data();
    src.mask = n - 1;
    src.validFrom = 0;
    src.readyEnd = static_cast<std::int64_t> (n);
    int moved = 0, stretched = 0;
    const auto grains = [&] (const gss::GravityWell& well, const float* fall = nullptr) {
        gss::GrainEngine e;
        e.prepare (sr, 1);
        gss::GrainSettings s;
        s.startSec = 2.0;  // (history behind: the stretched grains read from further back)
        s.speed = 0.0;
        s.lengthScale = 4.0;
        e.start (s, 9, 1);
        e.setWell (well);
        if (fall != nullptr)
            e.setFallSteps (fall);
        const int total = 12 * sr;
        std::vector<float> l (static_cast<std::size_t> (total)), r (l.size());
        for (int at = 0; at < total; at += 256)
            e.render (&src, l.data() + at, r.data() + at, std::min (256, total - at));
        moved += e.displacedGrains();
        stretched += e.stretchedGrains();
        return l;
    };
    // Power by frequency (the left channel, 65536 samples from 2 s).
    const auto spectrum = [sr] (const std::vector<float>& x) {
        const int n2 = 65536;
        gss::dsp::RealFft fft (n2);
        std::vector<float> frame (static_cast<std::size_t> (n2));
        const auto at = static_cast<std::size_t> (2 * sr);
        for (int i = 0; i < n2; ++i)
            frame[static_cast<std::size_t> (i)] = x[at + static_cast<std::size_t> (i)] * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * i / n2));
        std::vector<std::complex<float>> spec (static_cast<std::size_t> (fft.numBins()));
        fft.forward (frame.data(), spec.data());
        std::vector<double> p (spec.size());
        for (std::size_t b = 0; b < spec.size(); ++b)
            p[b] = std::norm (spec[b]);
        return p;
    };
    const auto band = [sr] (const std::vector<double>& p, double lo, double hi) {
        double sum = 0.0;
        for (std::size_t b = 0; b < p.size(); ++b)
            if (const double hz = static_cast<double> (b) * sr / 65536.0; hz >= lo && hz < hi)
                sum += p[b];
        return sum;
    };
    const auto centroid = [&] (const std::vector<double>& p) {
        double sum = 0.0, w = 0.0;
        for (std::size_t b = 0; b < p.size(); ++b)
            if (const double hz = static_cast<double> (b) * sr / 65536.0; hz >= 100.0 && hz < 1100.0)
            {
                sum += p[b];
                w += p[b] * hz;
            }
        return w / std::max (sum, 1e-30);
    };
    const auto levelDb = [sr] (const std::vector<float>& x) {
        double s = 0.0;
        for (std::size_t i = static_cast<std::size_t> (sr); i < static_cast<std::size_t> (11 * sr); ++i)
            s += static_cast<double> (x[i]) * x[i];
        return 10.0 * std::log10 (s / (10.0 * sr) + 1e-30);
    };
    gss::GravityWell sink;
    sink.amount = 1.0f;
    sink.x = 0.0f;
    sink.z = 0.0f;
    gss::GravityWell hole = sink, fall = sink;
    hole.mode = gss::WellMode::blackHole;
    fall.mode = gss::WellMode::fall;
    const auto none = grains ({}), sunk = grains (sink), dived = grains (hole);
    const auto pn = spectrum (none), ps = spectrum (sunk), ph = spectrum (dived);
    const double lowShare = band (ph, 20.0, 500.0) / band (ph, 20.0, 24000.0);
    std::printf ("  well modes on 1 kHz grains: centroid without %.0f Hz, sink %.0f, black hole %.0f; below 500 Hz %.0f %% (black hole); level against "
                 "without: sink %+.1f dB, black hole %+.1f dB\n",
                 centroid (pn), centroid (ps), centroid (ph), 100.0 * lowShare, levelDb (sunk) - levelDb (none), levelDb (dived) - levelDb (none));
    CHECK (centroid (ph) < centroid (ps) - 100.0 && lowShare > 0.1);
    CHECK (std::abs (levelDb (dived) - levelDb (none)) < 1.5);
    // The fall: A4 in A major, falling by its steps (G#, F#, E, D, C#, B, A): power on them, not between.
    std::vector<float> a4 (n);
    for (std::size_t i = 0; i < n; ++i)
        a4[i] = static_cast<float> (0.5 * std::sin (6.283185307179586 * 440.0 * static_cast<double> (i) / sr));
    src.ring[0] = src.ring[1] = a4.data();
    const float aMajor[] { 0.0f, -1.0f, -3.0f, -5.0f, -7.0f, -8.0f, -10.0f, -12.0f };
    const auto fell = grains (fall, aMajor);
    const auto pf = spectrum (fell);
    double on = 0.0, off = 0.0;
    for (int semi = -12; semi <= 0; ++semi)
    {
        const double hz = 440.0 * std::pow (2.0, semi / 12.0);
        const double near = band (pf, hz * std::pow (2.0, -0.3 / 12.0), hz * std::pow (2.0, 0.3 / 12.0));
        const int pc = ((9 + semi) % 12 + 12) % 12;
        const bool inKey = pc == 9 || pc == 11 || pc == 1 || pc == 2 || pc == 4 || pc == 6 || pc == 8;
        (inKey ? on : off) += near;
    }
    const double lowest = band (pf, 215.0, 225.0) / band (pf, 20.0, 24000.0), e4 = band (pf, 325.0, 334.0) / band (pf, 20.0, 24000.0);
    std::printf ("  well modes, the fall in key on A4: on the scale's notes %.1f times what lies between; E4 %.1f %%, A3 %.1f %% of it; level %+.1f dB\n",
                 on / std::max (off, 1e-30), 100.0 * e4, 100.0 * lowest, levelDb (fell) - levelDb (none));
    CHECK (on > 5.0 * off && e4 > 0.01 && lowest > 0.01);
    CHECK (std::abs (levelDb (fell) - levelDb (none)) < 2.0);
    std::printf ("  well modes: grains stretched %d (black hole and fall), moved %d\n", stretched, moved);
    CHECK (moved == 0 && stretched > 40);  // (a stretched grain kept once in as many times as it is longer)

    // Through the instrument: grains (0.3) dive and fall (each its own sound); tiles (0.9) as the sink.
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 3.0);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    int movedHere = 0;
    const auto play = [&] (float shape, const gss::GravityWell& well) {
        gss::Instrument inst;
        inst.prepare (asset, layouts, nullptr, 256);
        gss::InstrumentSettings s;
        s.grains.shape = shape;
        s.grains.startSec = 1.0;
        s.well = well;
        inst.setSettings (s);
        inst.setOffline (true);
        auto out = playPhrase (inst, { { 60, 0, 0.0, 1.2 } }, sr, 1.5, 256);
        movedHere += inst.stats().displacedGrains;
        return out;
    };
    const auto s3 = play (0.3f, sink), h3 = play (0.3f, hole), f3 = play (0.3f, fall);
    const auto s9 = play (0.9f, sink), h9 = play (0.9f, hole), f9 = play (0.9f, fall);
    std::printf ("  well modes through the instrument: grains, black hole %s, fall %s from the sink; tiles %s; grains moved %d\n",
                 h3 != s3 ? "differs" : "SAME", f3 != s3 && f3 != h3 ? "differs" : "SAME", h9 == s9 && f9 == s9 ? "as the sink" : "CHANGED", movedHere);
    CHECK (h3 != s3 && f3 != s3 && f3 != h3 && h9 == s9 && f9 == s9 && movedHere == 0);
}

// The panes' other kinds (2026-11-09, dsp/GlassTypes.h; ARCHITECTURE §12.16), each on its own, then
// through the instrument (grains and tiles alike: the sends).
void testGlassTypes()
{
    const int sr = 48000;
    std::mt19937 rng (5);
    std::normal_distribution<float> gauss (0.0f, 0.1f);
    const auto noise = [&] (int samples) {
        std::vector<float> v (static_cast<std::size_t> (samples));
        for (float& x : v)
            x = gauss (rng);
        return v;
    };
    const auto power = [] (const std::vector<float>& x, std::size_t from, std::size_t to) {
        double s = 0.0;
        to = std::min (to, x.size());
        for (std::size_t i = from; i < to; ++i)
            s += static_cast<double> (x[i]) * x[i];
        return s / std::max<std::size_t> (1, to > from ? to - from : 1);
    };
    const auto dB = [] (double p) { return 10.0 * std::log10 (p + 1e-30); };
    // Power by frequency of x[from, from + 16384) (Hann).
    const auto spectrum = [] (const std::vector<float>& x, std::size_t from) {
        const int n2 = 16384;
        gss::dsp::RealFft fft (n2);
        std::vector<float> frame (static_cast<std::size_t> (n2));
        for (int i = 0; i < n2; ++i)
            frame[static_cast<std::size_t> (i)] = x[from + static_cast<std::size_t> (i)] * static_cast<float> (0.5 - 0.5 * std::cos (6.283185307179586 * i / n2));
        std::vector<std::complex<float>> spec (static_cast<std::size_t> (fft.numBins()));
        fft.forward (frame.data(), spec.data());
        std::vector<double> p (spec.size());
        for (std::size_t b = 0; b < spec.size(); ++b)
            p[b] = std::norm (spec[b]);
        return p;
    };
    const auto near = [sr] (const std::vector<double>& p, double hz, double width) {
        double s = 0.0, all = 0.0;
        for (std::size_t b = 0; b < p.size(); ++b)
        {
            const double f = static_cast<double> (b) * sr / 16384.0;
            all += p[b];
            if (std::abs (f - hz) < width)
                s += p[b];
        }
        return s / std::max (all, 1e-30);
    };
    const gss::Key aMajor { 9, gss::Mode::major };

    // Talk at 120 BPM: a new vowel every eighth (250 ms): each eighth's centroid away from the last;
    // as loud as what goes in.
    {
        gss::dsp::TalkGlass talk;
        talk.prepare (sr);
        const int total = 4 * sr;
        const auto in = noise (total);
        std::vector<float> l (static_cast<std::size_t> (total)), r (l.size());
        for (int at = 0; at < total; at += 256)
            talk.process (in.data() + at, in.data() + at, l.data() + at, r.data() + at, std::min (256, total - at), at / 24000.0, 24000.0, 0.5f);
        double moved = 0.0;
        int changes = 0;
        double before = -1.0;
        for (int k = 4; k < 14; ++k)  // (eighths from 1 s: the level settled)
        {
            const auto from = static_cast<std::size_t> (k * sr / 4 + sr / 8 - 8192);
            const auto p = spectrum (l, from);
            double sum = 0.0, w = 0.0;
            for (std::size_t b = 0; b < p.size(); ++b)
                if (const double f = static_cast<double> (b) * sr / 16384.0; f > 150.0 && f < 4000.0)
                {
                    sum += p[b];
                    w += p[b] * f;
                }
            const double c = w / sum;
            if (before > 0.0)
            {
                moved += std::abs (c - before);
                ++changes;
            }
            before = c;
        }
        moved /= std::max (1, changes);
        const double level = dB (power (l, static_cast<std::size_t> (sr), static_cast<std::size_t> (total))) - dB (power (in, static_cast<std::size_t> (sr), static_cast<std::size_t> (total)));
        // (review) the same whatever the blocks it is given
        const auto inBlocks = [&] (int block) {
            gss::dsp::TalkGlass again;
            again.prepare (sr);
            std::vector<float> a (static_cast<std::size_t> (sr)), b (a.size());
            for (int at = 0; at < sr; at += block)
                again.process (in.data() + at, in.data() + at, a.data() + at, b.data() + at, std::min (block, sr - at), at / 24000.0, 24000.0, 0.5f);
            return a;
        };
        const bool alike = inBlocks (64) == inBlocks (500);
        std::printf ("  glass, talking: each eighth's centroid on average %.0f Hz from the last; level %+.1f dB; alike at 64- and 500-sample blocks %s\n", moved,
                     level, alike ? "yes" : "NO");
        CHECK (moved > 150.0 && std::abs (level) < 1.5 && alike);
    }
    // Frost: a 0.2 s burst leaves a ghost (0.3 s in still within 15 dB, gone 2 s on), none before the
    // burst could reach it (its window: 43 ms); in key: its power on the key's notes.
    {
        const auto ghostOf = [&] (bool inKey, std::vector<float>& l) {
            gss::dsp::FrostGlass frost;
            frost.prepare (sr);
            frost.setSettings (0.5f, inKey, aMajor);
            const int total = 5 * sr;
            std::vector<float> in (static_cast<std::size_t> (total), 0.0f);
            const auto burst = noise (sr / 5);
            std::copy (burst.begin(), burst.end(), in.begin() + sr / 2);
            l.assign (static_cast<std::size_t> (total), 0.0f);
            std::vector<float> r (l.size());
            for (int at = 0; at < total; at += 256)
                frost.process (in.data() + at, in.data() + at, l.data() + at, r.data() + at, std::min (256, total - at));
            return frost.idle();
        };
        std::vector<float> free, keyed;
        const bool idle = ghostOf (false, free);
        ghostOf (true, keyed);
        const double during = power (free, static_cast<std::size_t> (sr / 2 + sr / 10), static_cast<std::size_t> (sr / 2 + sr / 5));
        const double later = power (free, static_cast<std::size_t> (sr / 2 + sr / 5 + 3 * sr / 10), static_cast<std::size_t> (sr / 2 + sr / 5 + 4 * sr / 10));
        const double gone = power (free, static_cast<std::size_t> (sr / 2 + sr / 5 + 2 * sr), static_cast<std::size_t> (3 * sr + sr / 2));
        const double early = power (free, static_cast<std::size_t> (sr / 2), static_cast<std::size_t> (sr / 2 + sr / 50));
        const auto pk = spectrum (keyed, static_cast<std::size_t> (sr / 2 + sr / 5));
        double on = 0.0, off = 0.0;
        for (int semi = -24; semi <= 24; ++semi)
        {
            const double hz = 440.0 * std::pow (2.0, semi / 12.0);
            const int pc = ((9 + semi) % 12 + 12) % 12;
            (gss::degreeIndex (pc, aMajor) >= 0 ? on : off) += near (pk, hz, hz * 0.015);
        }
        std::printf ("  glass, frost: 0.3 s after the burst %+.1f dB, 2 s after %+.1f dB, the first 20 ms %+.1f dB; idle afterwards %s; in key, on its notes "
                     "%.1f times what is between\n",
                     dB (later) - dB (during), dB (gone) - dB (during), dB (early) - dB (during), idle ? "yes" : "NO", on / std::max (off, 1e-30));
        CHECK (dB (later) - dB (during) > -15.0 && dB (gone) - dB (during) < -40.0 && dB (early) - dB (during) < -20.0 && idle);
        CHECK (on > 4.0 * off);
    }
    // Shatter: a 30 ms burst thrown 20 .. 320 ms later (tone 0.5), nothing past 0.8 s, left and right apart.
    {
        gss::dsp::ShatterGlass shatter;
        shatter.prepare (sr);
        const int total = 2 * sr;
        std::vector<float> in (static_cast<std::size_t> (total), 0.0f);
        const auto burst = noise (3 * sr / 10);  // (0.3 s: a dozen shards or so)
        std::copy (burst.begin(), burst.end(), in.begin() + sr / 2);
        std::vector<float> l (static_cast<std::size_t> (total)), r (l.size());
        for (int at = 0; at < total; at += 256)
            shatter.process (in.data() + at, in.data() + at, l.data() + at, r.data() + at, std::min (256, total - at), 0.5f);
        const auto at = [sr] (double s) { return static_cast<std::size_t> (s * sr); };
        const double thrown = power (l, at (0.52), at (1.15)) + power (r, at (0.52), at (1.15));
        const double after = power (l, at (1.5), at (2.0)) + power (r, at (1.5), at (2.0));
        double leftMost = 0.0, rightMost = 0.0;  // (10 ms windows: how far to one side)
        for (std::size_t w = at (0.5); w + at (0.01) < at (1.2); w += at (0.01))
        {
            const double pl = power (l, w, w + at (0.01)), pr = power (r, w, w + at (0.01));
            if (pl + pr > 1e-9)
            {
                leftMost = std::max (leftMost, dB (pl) - dB (pr));
                rightMost = std::max (rightMost, dB (pr) - dB (pl));
            }
        }
        std::printf ("  glass, shatter: thrown after the burst %s, nothing past 1.5 s %s, shards up to %.0f dB left, %.0f dB right\n", thrown > 1e-6 ? "yes" : "NO",
                     after < 1e-12 ? "yes" : "NO", leftMost, rightMost);
        CHECK (thrown > 1e-6 && after < 1e-12 && leftMost > 6.0 && rightMost > 6.0);
    }
    // Shift: 440 + 880 Hz by +150 Hz: 590 + 1030 (not twice 590), the images 30 dB down; in key (A
    // major), 427 and 480 Hz onto G# (415) and B (494).
    {
        const auto shifted = [&] (const std::vector<double>& hzs, float by, bool inKey) {
            gss::dsp::ShiftGlass shift;
            shift.prepare (sr);
            shift.setSettings (by, false, inKey, aMajor);
            const int total = 2 * sr;
            std::vector<float> in (static_cast<std::size_t> (total));
            for (int i = 0; i < total; ++i)
            {
                double v = 0.0;
                for (double hz : hzs)
                    v += 0.2 * std::sin (6.283185307179586 * hz * i / sr);
                in[static_cast<std::size_t> (i)] = static_cast<float> (v);
            }
            std::vector<float> l (static_cast<std::size_t> (total)), r (l.size());
            for (int at = 0; at < total; at += 256)
                shift.process (in.data() + at, in.data() + at, l.data() + at, r.data() + at, std::min (256, total - at));
            return spectrum (l, static_cast<std::size_t> (sr));
        };
        const auto p = shifted ({ 440.0, 880.0 }, 150.0f, false);
        const double ok = near (p, 590.0, 6.0) + near (p, 1030.0, 6.0), images = near (p, 290.0, 6.0) + near (p, 730.0, 6.0) + near (p, 1180.0, 6.0);
        const auto k = shifted ({ 427.2, 479.6 }, 0.0f, true);
        const double onNotes = near (k, 415.3, 5.0) + near (k, 493.9, 5.0), between = near (k, 427.2, 3.0) + near (k, 479.6, 3.0);
        std::printf ("  glass, shift: 590 + 1030 Hz %.0f %% of it, images %.1f dB under; in key: on G# and B %.0f %%, left between %.1f %%\n", 100.0 * ok,
                     dB (ok / std::max (images, 1e-30)), 100.0 * onNotes, 100.0 * between);
        CHECK (ok > 0.9 && dB (ok / std::max (images, 1e-30)) > 30.0);
        CHECK (onNotes > 0.5 && between < 0.05);
    }
    // The split at a pane's edge: talking glass by power (its dry and wet powers add to 1).
    {
        gss::Room room;
        room.panes[0] = { 1.0f, 0.0f, 0.5f, 0.5f, gss::GlassColour::a, gss::GlassType::talk };
        float out[gss::room::numSends] {};
        float dry = 1.0f;
        double worst = 0.0;
        for (float x = 0.0f; x < 0.6f; x += 0.02f)
        {
            gss::room::sendsAt (room.used(), x, 0.5f, out, dry);
            const double wet = out[gss::room::glassSend] * dry;  // (the send is of the grain as it goes on)
            worst = std::max (worst, std::abs (static_cast<double> (dry) * dry + wet * wet - 1.0));
        }
        std::printf ("  glass, talking at its edge: dry and wet powers add to 1 within %.3f\n", worst);
        CHECK (worst < 0.01);
    }
    // Through the instrument: each kind changes the sound, grains (0.3) and tiles (0.9); coloured as before.
    const gss::SlotAsset asset = arpeggioNoiseAsset (sr, 3.0);
    gss::TimeBandLayoutTable layouts;
    layouts.build (sr, asset.fftSize, gss::timeBandSemitones (0.6f));
    const auto play = [&] (float shape, gss::GlassType type, bool pane = true) {
        gss::Instrument inst;
        inst.prepare (asset, layouts, nullptr, 256);
        gss::InstrumentSettings s;
        s.grains.shape = shape;
        s.grains.startSec = 1.0;
        s.releaseSec = 0.1;  // (the note gone soon after it ends: what rings on is the glass's)
        if (pane)
            s.room.panes[0] = { 1.0f, 0.0f, 0.0f, 1.0f, gss::GlassColour::a, type };
        inst.setSettings (s);
        inst.setOffline (true);
        return playPhrase (inst, { { 60, 0, 0.0, 1.2 } }, sr, 2.0, 256);
    };
    // (review) Their own sound, not only the grain's dry share changed: the frost and the shards ring
    // on after the note (6 dB over no glass's tail); the talking and shifted glass heard (within 4 dB
    // of no glass: as loud as what goes in).
    const auto band = [sr] (const std::vector<float>& x, double a, double b) {
        double sum = 0.0;
        const auto half = x.size() / 2;
        for (std::size_t i = static_cast<std::size_t> (a * sr); i < static_cast<std::size_t> (b * sr) && i < half; ++i)
            sum += static_cast<double> (x[i]) * x[i] + static_cast<double> (x[half + i]) * x[half + i];
        return 10.0 * std::log10 (sum + 1e-30);
    };
    for (const float shape : { 0.3f, 0.9f })
    {
        const auto colour = play (shape, gss::GlassType::colour), none = play (shape, gss::GlassType::colour, false);
        bool each = true;
        std::string said;
        for (const auto t : { gss::GlassType::talk, gss::GlassType::frost, gss::GlassType::shatter, gss::GlassType::shift })
        {
            const auto other = play (shape, t);
            bool finite = true;
            for (float v : other)
                finite = finite && std::isfinite (v);
            const bool rings = t == gss::GlassType::frost || t == gss::GlassType::shatter;
            const double tail = band (other, 1.32, 1.6) - band (none, 1.32, 1.6), body = band (other, 0.3, 1.1) - band (none, 0.3, 1.1);
            const bool own = other != colour && finite && (rings ? tail > 6.0 : std::abs (body) < 4.0);
            char part[48];
            std::snprintf (part, sizeof part, " %s %.1f dB%s", rings ? "tail" : "body", rings ? tail : body, own ? "" : "(!)");
            said += part;
            each = each && own;
        }
        std::printf ("  glass kinds through the instrument (shape %.1f), against no glass: talk, frost, shatter, shift:%s\n", static_cast<double> (shape),
                     said.c_str());
        CHECK (each);
    }
}


// (2026-11-23) Where a sample's hits begin: four bass hits (a click, a low tone dying away) with
// silence between, found within 15 ms; a sound with no hits in it (a steady tone) has one, its start.
void testFindHits()
{
    const int sr = 48000;
    const double starts[] { 0.2, 0.7, 1.2, 1.7 };
    std::vector<float> left (static_cast<std::size_t> (2 * sr), 0.0f);
    std::uint32_t noise = 12345u;
    for (const double at : starts)
    {
        const int from = static_cast<int> (at * sr);
        for (int i = 0; i < static_cast<int> (0.35 * sr) && from + i < static_cast<int> (left.size()); ++i)
        {
            noise = noise * 1664525u + 1013904223u;
            const double t = static_cast<double> (i) / sr;
            const double click = i < static_cast<int> (0.003 * sr) ? 0.6 * (static_cast<double> (noise >> 8) / 8388608.0 - 1.0) : 0.0;
            left[static_cast<std::size_t> (from + i)] = static_cast<float> (click + 0.5 * std::exp (-t / 0.08) * std::sin (2.0 * 3.14159265358979 * 55.0 * t));
        }
    }
    std::vector<float> right = left;
    const float* channels[2] = { left.data(), right.data() };
    auto options = engineOptions();
    options.splitTransients = true;
    const auto asset = gss::buildSlotAsset (channels, 2, static_cast<int> (left.size()), sr, gss::Key { 9, gss::Mode::major }, options);
    std::printf ("  hits found:");
    for (const float h : asset.hits)
        std::printf (" %.3f", h);
    std::printf (" (made at 0.200 0.700 1.200 1.700)\n");
    CHECK (asset.hits.size() == 4);
    for (std::size_t i = 0; i < std::min<std::size_t> (4, asset.hits.size()); ++i)
        CHECK (std::abs (asset.hits[i] - starts[i]) < 0.015);
    CHECK (std::is_sorted (asset.hits.begin(), asset.hits.end()));
    // A steady tone from 0.5 s on: one, where it starts (the frames' energy, as it has no attacks to split).
    std::vector<float> tone (static_cast<std::size_t> (2 * sr), 0.0f);
    for (int i = sr / 2; i < 2 * sr; ++i)
        tone[static_cast<std::size_t> (i)] = 0.3f * static_cast<float> (std::sin (2.0 * 3.14159265358979 * 220.0 * i / sr));
    const float* toneChannels[2] = { tone.data(), tone.data() };
    const auto steady = gss::buildSlotAsset (toneChannels, 2, static_cast<int> (tone.size()), sr, gss::Key { 9, gss::Mode::major }, options);
    std::printf ("  a steady tone from 0.5 s: %d hit(s), the first at %.3f s\n", static_cast<int> (steady.hits.size()), steady.hits.empty() ? -1.0 : steady.hits[0]);
    CHECK (! steady.hits.empty() && std::abs (steady.hits[0] - 0.5) < 0.06);
}


// (2026-11-25) The spectral motion's places: in the sample's own range (its ends the room's sides),
// two octaves at the least about its middle, none known: 40 Hz .. 16 kHz; a silent sample has none.
void testSpectralPlace()
{
    using gss::placement::spectralPlace;
    const float lo = spectralPlace (100.0, 100.0f, 3200.0f), hi = spectralPlace (3200.0, 100.0f, 3200.0f), mid = spectralPlace (565.7, 100.0f, 3200.0f);
    const float narrowLow = spectralPlace (400.0, 900.0f, 1100.0f), narrowHigh = spectralPlace (2400.0, 900.0f, 1100.0f);
    const float none = spectralPlace (800.0, 0.0f, 0.0f);
    std::printf ("  spectral places: 100 Hz %.2f, 566 Hz %.2f, 3.2 kHz %.2f in 100 .. 3200; a narrow sample's 400 Hz %.2f, 2.4 kHz %.2f; unknown 800 Hz %.2f\n", lo, mid,
                 hi, narrowLow, narrowHigh, none);
    CHECK (lo == 0.0f && hi == 1.0f && std::abs (mid - 0.5f) < 0.01f && narrowLow < 0.1f && narrowHigh > 0.9f && std::abs (none - 0.5f) < 0.01f);
    gss::SlotAsset silent;
    silent.numBins = 9;
    silent.numLayers = 1;
    silent.numFrames = 2;
    silent.fftSize = 16;
    silent.sampleRate = 48000;
    silent.W.assign (9, 0.0f);
    silent.H.assign (2, 0.0f);
    gss::measureSpectrumRange (silent);
    CHECK (silent.spectrumLowHz == 0.0f && silent.spectrumHighHz == 0.0f);
}

int main (int argc, char** argv)
{
    std::setvbuf (stdout, nullptr, _IONBF, 0);  // a crash keeps everything printed so far
    // An argument runs only the tests whose names contain it.
    const char* only = argc > 1 ? argv[1] : nullptr;
    int ran = 0;
    const auto wanted = [only, &ran] (const char* name) {
        const bool yes = only == nullptr || std::strstr (name, only) != nullptr;
        ran += yes ? 1 : 0;
        return yes;
    };
#define RUN(test)          \
    do                     \
    {                      \
        if (wanted (#test)) \
            test();        \
    } while (false)
    RUN (testSnap);
    RUN (testSteps);
    RUN (testShift);
    int rows = 0;
    if (wanted ("testGolden"))
        rows = testGolden();
    RUN (testRealFft);
    RUN (testFindHits);
    RUN (testSpectralPlace);
    RUN (testHalf);
    RUN (testSimd4);
    RUN (testGrainFours);
    RUN (testLayerStreamFours);
    RUN (testFastExp2);
    RUN (testRegionDeltas);
    RUN (testAccumulateRuns);
    RUN (testAsset);
    RUN (testTileEnginePitch);
    RUN (testTileEngineCache);
    RUN (testTileEngineEnergy);
    RUN (testTileEngineLevel);
    RUN (testTileEngineStatic);
    RUN (testTileAccumulationModel);
    RUN (testTileEngineStaticLevel);
    RUN (testUnitFromPhase);
    RUN (testAssetPitchedShare);
    RUN (testRegionRotations);
    RUN (testAddRotatedRegions);
    RUN (testLayerStream);
    RUN (testLayerStreamRichTone);
    RUN (testMatchPeaks);
    RUN (testPitchedShareFrame);
    RUN (testAssetRegionsAndValidation);
    RUN (testLayerStreamRing);
    RUN (testLayerStreamBandEdges);
    RUN (testGrainEngineDetails);
    RUN (testGrainVoice);
    RUN (testTimeBandLayout);
    RUN (testLayerStreamBands);
    RUN (testGrainVoiceBands);
    RUN (testGrainEngineBehaviour);
    RUN (testLayerStreamBandModes);
    RUN (testTimeBandLayoutTable);
    RUN (testStartWindow);
    RUN (testLayerStreamLayoutSwitch);
    RUN (testTimeVoiceFill);
    RUN (testTimeVoiceStartFrom);
    RUN (testLayerStreamRenderAgain);
    RUN (testTimeVoiceSnapAgain);
    RUN (testNewVoiceFirstBlock);
    RUN (testTimeVoiceWrapGuard);
    RUN (testTimeVoiceSprayFit);
    RUN (testRealtimeWorkers);
    RUN (testWorkersBeforeJob);
    RUN (testInstrumentOffline);
    RUN (testFramesAhead);
    RUN (testInstrumentBehaviour);
    RUN (testInstrumentAllOffReset);
    RUN (testAnalysisCancel);
    RUN (testDefaultsUnchanged);
    RUN (testPlacement);
    RUN (testTracks);
    RUN (testClassicBands);
    RUN (testTrackPieces);
    RUN (testMaterial);
    RUN (testParticleStage);
    RUN (testSpaceObjects);
    RUN (testGlitches);
    RUN (testGrainWork);
    RUN (testGrainCeiling);
    RUN (testGrainCeilingInstrument);
    RUN (testCrushedByEights);
    RUN (testWellModes);
    RUN (testGlassTypes);
    RUN (testFog);
    RUN (testStringsAndGlass);
    RUN (testRoomTail);
    RUN (testCpuGate);
    RUN (testMotion);
    RUN (testLayerPrograms);
    RUN (testLayerPlayheads);
    RUN (testLayerLevels);
    RUN (testLayerLevelTargets);
    RUN (testTransientGroups);
    RUN (testGlobalSync);
    RUN (testLoop);
    RUN (testLayerRandom);
    RUN (testLiveChanges);
    RUN (testLiveTransients);
    RUN (testLiveEdges);
    RUN (testWorkCounters);
    RUN (testReachCatchUp);
    RUN (testTileFrameSteps);
    RUN (testTileFramesSpread);
    RUN (testKeyDetect);
    RUN (testAlignedSnap);
    RUN (testParticles);
    RUN (testAssetFile);
    RUN (testAB);
    RUN (testCurves);
    RUN (testClassic);
    RUN (testDisplayBands);
    RUN (testGrainExtras);
    RUN (testVoiceExtras);
    RUN (testRandomSteps);
    RUN (testMatchWithAttacks);
    RUN (testParallelFor);
    RUN (testTransientSplit);
    RUN (testNmf);
    RUN (testLinearGrainSource);
    RUN (testTransientStream);
    RUN (testInstrumentTransients);
    RUN (testLevels);
    RUN (testBrickwallLimiter);
    RUN (testSoundingRms);
    if (ran == 0)  // a name that matches nothing is a mistake, not a pass
    {
        std::printf ("FAILED (no test's name contains \"%s\")\n", only);
        return 1;
    }
    std::printf ("%s (%d failures, %d golden rows)\n", failures == 0 ? "OK" : "FAILED", failures, rows);
    return failures == 0 ? 0 : 1;
}
