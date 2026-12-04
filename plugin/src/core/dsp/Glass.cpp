#include "core/dsp/Glass.h"

#include <algorithm>
#include <cmath>

namespace gss::dsp
{
namespace
{
constexpr double pi = 3.14159265358979323846;
struct Formant
{
    float hz, bandwidth, gain;
};
constexpr std::array<std::array<Formant, 3>, 5> vowels { {
    { { { 800.0f, 80.0f, 1.0f }, { 1150.0f, 90.0f, 0.7f }, { 2900.0f, 120.0f, 0.5f } } },  // a
    { { { 400.0f, 80.0f, 1.0f }, { 1600.0f, 90.0f, 0.7f }, { 2700.0f, 120.0f, 0.5f } } },  // e
    { { { 280.0f, 80.0f, 1.0f }, { 2250.0f, 90.0f, 0.7f }, { 2900.0f, 120.0f, 0.5f } } },  // i
    { { { 450.0f, 80.0f, 1.0f }, { 800.0f, 90.0f, 0.7f }, { 2830.0f, 120.0f, 0.5f } } },   // o
    { { { 325.0f, 80.0f, 1.0f }, { 700.0f, 90.0f, 0.7f }, { 2530.0f, 120.0f, 0.5f } } },   // u
} };
} // namespace

void Glass::prepare (int rate) noexcept
{
    sampleRate = std::max (8000, rate);
    follow = std::exp (-1.0 / (0.3 * sampleRate));
    configured = false;
    numBands = 0;
    reset();
}

void Glass::reset() noexcept
{
    makeUpNow = makeUp;
    makeUpStep = 0.0f;
    inPower = outPower = 0.0;
    level = makeUp;
    for (Band& b : bands)
        for (int c = 0; c < 2; ++c)
            b.z1[c] = b.z2[c] = 0.0;
    quiet = true;
    silent = 0;
}

void Glass::setColour (GlassColour colour, const Key& key, const int* chordPcs, int chordCount) noexcept
{
    (void) key;
    std::array<int, maxChordNotes> chord { -1, -1, -1, -1, -1, -1, -1, -1 };
    if (colour == GlassColour::chord)
        for (int c = 0; c < std::min (chordCount, maxChordNotes); ++c)
            chord[static_cast<std::size_t> (c)] = chordPcs != nullptr ? chordPcs[c] : -1;
    if (configured && colour == colourSetting && chord == chordSetting)
        return;
    configured = true;
    colourSetting = colour;
    chordSetting = chord;
    // The bands (their state kept where a band stays: a chord's change moves the filters on).
    const auto setBand = [this] (int i, double hz, double q, float gain) {
        Band& b = bands[static_cast<std::size_t> (i)];
        if (i >= numBands || std::abs (b.hz - static_cast<float> (hz)) > 0.01f)
            for (int c = 0; c < 2; ++c)
                b.z1[c] = b.z2[c] = 0.0;  // (a band moved to another note starts afresh: no old note's energy in it)
        const double w = 2.0 * pi * std::min (hz, 0.45 * sampleRate) / sampleRate, alpha = std::sin (w) / (2.0 * q), a0 = 1.0 + alpha;
        b.b0 = alpha / a0;
        b.b2 = -alpha / a0;
        b.a1 = -2.0 * std::cos (w) / a0;
        b.a2 = (1.0 - alpha) / a0;
        b.gain = gain;
        b.hz = static_cast<float> (hz);
    };
    // The level: white noise over 20 Hz .. 20 kHz through the bank (each band's noise bandwidth
    // pi/2 x its width) brought to -3 dB, whatever the rate, at most +9.5 dB (a tone on a formant not
    // pushed too far: a vowel's bank on white noise then some -9 dB).
    constexpr double audible = 20000.0;
    double power = 0.0;
    int n = 0;
    if (colour != GlassColour::chord)
    {
        for (const Formant& f : vowels[static_cast<std::size_t> (std::clamp (static_cast<int> (colour), 0, 4))])
        {
            setBand (n++, f.hz, f.hz / f.bandwidth, f.gain);
            power += static_cast<double> (f.gain) * f.gain * (pi / 2.0) * f.bandwidth / audible;
        }
    }
    else
        for (int midi = 45; midi <= 105 && n < maxBands; ++midi)
        {
            const int pc = midi % 12;
            if (std::find (chord.begin(), chord.end(), pc) == chord.end())
                continue;
            const double hz = 440.0 * std::exp2 ((midi - 69) / 12.0);
            if (hz < 110.0 || hz > 3500.0)
                continue;
            setBand (n++, hz, 25.0, 1.0f);
            power += (pi / 2.0) * (hz / 25.0) / audible;
        }
    for (int i = n; i < numBands; ++i)
        for (int c = 0; c < 2; ++c)
            bands[static_cast<std::size_t> (i)].z1[c] = bands[static_cast<std::size_t> (i)].z2[c] = 0.0;
    numBands = n;
    makeUp = power > 0.0 ? static_cast<float> (std::min (3.0, std::sqrt (0.5 / power))) : 0.0f;
    makeUpStep = (makeUp - makeUpNow) / (0.01f * static_cast<float> (sampleRate));
}

void Glass::process (const float* inLeft, const float* inRight, float* outLeft, float* outRight, int count) noexcept
{
    const float* in[2] = { inLeft, inRight };
    float* out[2] = { outLeft, outRight };
    for (int i = 0; i < count; ++i)
    {
        const float xl = in[0] != nullptr ? in[0][i] : 0.0f, xr = in[1] != nullptr ? in[1][i] : 0.0f;
        if (std::abs (xl) > 1.0e-9f || std::abs (xr) > 1.0e-9f)
        {
            quiet = false;
            silent = 0;
        }
        else if (quiet)
            continue;
        else
            ++silent;
        if (makeUpNow != makeUp)
            makeUpNow = makeUpStep > 0.0f ? std::min (makeUp, makeUpNow + makeUpStep) : std::max (makeUp, makeUpNow + makeUpStep);
        float loudest = 0.0f;
        double powerOut = 0.0;
        for (int c = 0; c < 2; ++c)
        {
            const double x = c == 0 ? xl : xr;
            double sum = 0.0;
            for (int b = 0; b < numBands; ++b)
            {
                Band& f = bands[static_cast<std::size_t> (b)];
                const double y = f.b0 * x + f.z1[c];
                f.z1[c] = -f.a1 * y + f.z2[c];
                f.z2[c] = f.b2 * x - f.a2 * y;
                sum += y * f.gain;
            }
            out[c][i] += static_cast<float> (sum) * level;
            powerOut += sum * sum;
            loudest = std::max (loudest, static_cast<float> (std::abs (sum)));
        }
        // What comes out follows what goes in (3 dB under), from the colour's estimate on.
        inPower = follow * inPower + (1.0 - follow) * (static_cast<double> (xl) * xl + static_cast<double> (xr) * xr);
        outPower = follow * outPower + (1.0 - follow) * powerOut;
        const double wanted = outPower > 1.0e-20 && inPower > 1.0e-20 ? std::sqrt (0.5 * inPower / outPower) : static_cast<double> (makeUpNow);
        const double target = std::clamp (wanted, 1.0, 6.0);
        level = static_cast<float> (level + (target - level) * (1.0 - follow));
        if (silent > sampleRate / 4 && loudest < 1.0e-6f)
        {
            quiet = true;
            for (Band& b : bands)
                for (int c = 0; c < 2; ++c)
                    b.z1[c] = b.z2[c] = 0.0;
        }
    }
}

} // namespace gss::dsp
