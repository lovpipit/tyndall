#include "core/dsp/Fog.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gss::dsp
{
namespace
{
constexpr double twoPi = 6.283185307179586476925286766559;
// The fog's steady level was set against white noise sent in (tests/CoreTests.cpp testFog): the
// short-time frames' random phases add up in power, not as the frames they came from.
constexpr float levelGain = 2.0f;
} // namespace

Fog::Fog() = default;
Fog::~Fog() = default;

void Fog::prepare (int rate)
{
    sampleRate = std::max (8000, rate);
    int size = 4096;
    while (size * 48000 < sampleRate * 4096 * 3 / 4 && size < 32768)  // (4096 up to 64 kHz, then 8192 ...)
        size *= 2;
    n = size;
    hop = n / 8;
    bins = n / 2 + 1;
    fft = std::make_unique<RealFft> (n);
    window.assign (static_cast<std::size_t> (n), 0.0f);
    for (int i = 0; i < n; ++i)
        window[static_cast<std::size_t> (i)] = static_cast<float> (0.5 - 0.5 * std::cos (twoPi * i / n));
    for (int c = 0; c < 2; ++c)
    {
        timeIn[c].assign (static_cast<std::size_t> (n), 0.0f);
        ola[c].assign (static_cast<std::size_t> (n), 0.0f);
        power[c].assign (static_cast<std::size_t> (bins), 0.0f);
        phase[c].assign (static_cast<std::size_t> (bins), 0.0f);
    }
    timeOut.assign (static_cast<std::size_t> (n), 0.0f);
    spec.assign (static_cast<std::size_t> (bins), {});
    for (auto* v : { &decay, &inject, &jitter, &advance, &moves })
        v->assign (static_cast<std::size_t> (bins), 0.0f);
    toBin.assign (static_cast<std::size_t> (bins), 0);
    for (int b = 0; b < bins; ++b)
    {
        const auto i = static_cast<std::size_t> (b);
        const double f = static_cast<double> (b) * sampleRate / n;
        const double h = std::clamp (std::log2 (std::max (f, 1.0) / 120.0) / std::log2 (9000.0 / 120.0), 0.0, 1.0);
        jitter[i] = static_cast<float> (0.2 + 2.2 * h);
        advance[i] = static_cast<float> (std::fmod (twoPi * static_cast<double> (b) * hop / n, twoPi));
    }
    tablesDirty = keyDirty = true;
    tables();
    keyTables();
    pullRate = static_cast<float> (inKeySetting * (1.0 - std::exp (-static_cast<double> (hop) / (sampleRate * 0.7))));
    reset();
}

void Fog::reset() noexcept
{
    for (int c = 0; c < 2; ++c)
    {
        std::fill (timeIn[c].begin(), timeIn[c].end(), 0.0f);
        std::fill (ola[c].begin(), ola[c].end(), 0.0f);
        std::fill (power[c].begin(), power[c].end(), 0.0f);
        for (std::size_t b = 0; b < phase[c].size(); ++b)
            phase[c][b] = static_cast<float> (twoPi * std::fmod (0.6180339887 * static_cast<double> (b + 1) * (c + 1), 1.0));
    }
    filled = 0;
    quiet = true;
    hopInput = false;
    silentHops = 0;
    rng = 0x5eedf06ull;
}

void Fog::setSettings (float tail, float inKey, const Key& key, std::uint16_t pcs) noexcept
{
    tail = std::isfinite (tail) ? std::clamp (tail, 0.0f, 1.0f) : 0.5f;
    inKey = std::isfinite (inKey) ? std::clamp (inKey, 0.0f, 1.0f) : 0.0f;
    if (inKey != inKeySetting)
    {
        inKeySetting = inKey;
        pullRate = static_cast<float> (inKey * (1.0 - std::exp (-static_cast<double> (hop) / (sampleRate * 0.7))));
    }
    pcs &= 0x0fffu;
    if (key.rootPc != keySetting.rootPc || key.mode != keySetting.mode || pcs != pcsSetting)
    {
        keySetting = key;
        pcsSetting = pcs;
        keyDirty = true;
        keyTables();
    }
    if (tail != tailSetting)
    {
        tailSetting = tail;
        tablesDirty = true;
        tables();
    }
}

void Fog::tables() noexcept
{
    if (! tablesDirty || decay.empty())
        return;
    tablesDirty = false;
    const double tailScale = std::exp2 ((static_cast<double> (tailSetting) - 0.5) * 4.0);  // 0.25 .. 4 times
    for (int b = 0; b < bins; ++b)
    {
        const auto i = static_cast<std::size_t> (b);
        const double f = static_cast<double> (b) * sampleRate / n;
        const double h = std::clamp (std::log2 (std::max (f, 1.0) / 120.0) / std::log2 (9000.0 / 120.0), 0.0, 1.0);
        const double t60 = 0.5 * std::pow (7.0 / 0.5, h) * tailScale;
        const double d = std::pow (10.0, -6.0 * hop / (sampleRate * t60));
        decay[i] = static_cast<float> (d);
        inject[i] = static_cast<float> ((1.0 - d) * std::pow (10.0, (-6.0 + 9.0 * h) / 10.0));
    }
}

void Fog::keyTables() noexcept
{
    if (! keyDirty || moves.empty())
        return;
    keyDirty = false;
    for (int b = 0; b < bins; ++b)
    {
        const auto i = static_cast<std::size_t> (b);
        const double f = static_cast<double> (b) * sampleRate / n;
        const double midi = 69.0 + 12.0 * std::log2 (std::max (f, 1.0) / 440.0);
        const int target = pcsSetting != 0u ? snapMidiToPcs (midi, pcsSetting) : snapMidi (midi, keySetting);
        moves[i] = f > 80.0 ? static_cast<float> (std::clamp ((std::abs (midi - target) - 0.12) / 0.3, 0.0, 1.0)) : 0.0f;
        toBin[i] = std::clamp (static_cast<int> (std::lround (440.0 * std::exp2 ((target - 69.0) / 12.0) * n / sampleRate)), 0, bins - 1);
    }
}

float Fog::gaussian() noexcept
{
    // (four uniforms: near enough to a unit normal for a wandering phase)
    float sum = 0.0f;
    for (int k = 0; k < 4; ++k)
    {
        rng = rng * 6364136223846793005ull + 1442695040888963407ull;
        sum += static_cast<float> (rng >> 40) * (1.0f / 16777216.0f);
    }
    return (sum - 2.0f) * 1.7320508f;
}

void Fog::frame() noexcept
{
    float loudest = 0.0f;
    for (int c = 0; c < 2; ++c)
    {
        for (int i = 0; i < n; ++i)
            timeOut[static_cast<std::size_t> (i)] = timeIn[c][static_cast<std::size_t> (i)] * window[static_cast<std::size_t> (i)];
        fft->forward (timeOut.data(), spec.data());
        float* p = power[c].data();
        float* ph = phase[c].data();
        for (int b = 0; b < bins; ++b)
        {
            const auto i = static_cast<std::size_t> (b);
            p[i] = p[i] * decay[i] + inject[i] * std::norm (spec[i]);
        }
        if (pullRate > 0.0f)
            for (int b = 0; b < bins; ++b)
            {
                const auto i = static_cast<std::size_t> (b);
                if (moves[i] <= 0.0f)
                    continue;
                const float moved = p[i] * moves[i] * pullRate;
                p[i] -= moved;
                p[static_cast<std::size_t> (toBin[i])] += 0.95f * moved;
            }
        for (int b = 0; b < bins; ++b)
        {
            const auto i = static_cast<std::size_t> (b);
            float a = ph[i] + advance[i] + jitter[i] * gaussian();
            a -= static_cast<float> (twoPi) * std::floor (a * static_cast<float> (1.0 / twoPi));
            ph[i] = a;
            const float m = std::sqrt (p[i]);
            loudest = std::max (loudest, p[i]);
            spec[i] = { m * std::cos (a), m * std::sin (a) };
        }
        spec[0] = { spec[0].real(), 0.0f };
        spec[static_cast<std::size_t> (bins - 1)] = { spec[static_cast<std::size_t> (bins - 1)].real(), 0.0f };
        fft->inverse (spec.data(), timeOut.data());
        // Hann x Hann at an eighth of the window overlaps to 3; then the fog's level.
        const float scale = levelGain / 3.0f;
        float* o = ola[c].data();
        for (int i = 0; i < n; ++i)
            o[i] += timeOut[static_cast<std::size_t> (i)] * window[static_cast<std::size_t> (i)] * scale;
    }
    // Quiet once nothing has come in for a window and what rings is far below hearing.
    const float floor = 0.5e-6f * static_cast<float> (n);  // (a bin's power for about -120 dBFS out)
    if (silentHops > n / hop && loudest < floor * floor)
    {
        quiet = true;
        for (int c = 0; c < 2; ++c)
        {
            std::fill (power[c].begin(), power[c].end(), 0.0f);
            std::fill (ola[c].begin(), ola[c].end(), 0.0f);
        }
    }
}

void Fog::process (const float* inLeft, const float* inRight, float* outLeft, float* outRight, int count) noexcept
{
    if (fft == nullptr)
        return;
    const float* in[2] = { inLeft, inRight };
    for (int done = 0; done < count;)
    {
        const int take = std::min (count - done, hop - filled);
        bool any = false;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < take && ! any; ++i)
                any = in[c] != nullptr && std::abs (in[c][done + i]) > 1.0e-9f;  // (a dying filter's denormals: nothing)
        if (quiet && ! any)
        {
            done += take;  // (nothing ringing, nothing coming: the frames would be silence)
            filled = 0;
            continue;
        }
        if (any)
        {
            quiet = false;
            hopInput = true;
        }
        float* out[2] = { outLeft, outRight };
        for (int c = 0; c < 2; ++c)
        {
            float* t = timeIn[c].data() + (n - hop) + filled;
            float* o = ola[c].data() + filled;
            for (int i = 0; i < take; ++i)
            {
                t[i] = in[c] != nullptr ? in[c][done + i] : 0.0f;
                out[c][done + i] += o[i];
            }
        }
        filled += take;
        done += take;
        if (filled == hop)
        {
            filled = 0;
            silentHops = hopInput ? 0 : silentHops + 1;
            hopInput = false;
            for (int c = 0; c < 2; ++c)
            {
                // The hop played: the overlap-add moves on; the input window moves on.
                std::memmove (ola[c].data(), ola[c].data() + hop, sizeof (float) * static_cast<std::size_t> (n - hop));
                std::fill (ola[c].begin() + (n - hop), ola[c].end(), 0.0f);
            }
            frame();
            for (int c = 0; c < 2; ++c)
                std::memmove (timeIn[c].data(), timeIn[c].data() + hop, sizeof (float) * static_cast<std::size_t> (n - hop));
        }
    }
}

} // namespace gss::dsp
