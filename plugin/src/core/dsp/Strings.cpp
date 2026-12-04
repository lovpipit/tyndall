#include "core/dsp/Strings.h"

#include <algorithm>
#include <cmath>

namespace gss::dsp
{
namespace
{
constexpr double twoPi = 6.283185307179586476925286766559;
// The strings' level against what is sent in (white noise: about 6 dB under it while it sounds,
// tests/CoreTests.cpp testStringsAndGlass).
constexpr float levelGain = 6.0f;
} // namespace

void Strings::prepare (int rate)
{
    sampleRate = std::max (8000, rate);
    gateStep = 1.0f / (0.02f * static_cast<float> (sampleRate));  // (a chord's strings come in and out over 20 ms)
    decaySetting = -1.0f;
    setTuning (Key {}, 0.5f, nullptr, 0);
    reset();
}

void Strings::reset() noexcept
{
    for (Mode& m : modes)
        m.y1 = m.y2 = 0.0;
    x1 = x2 = 0.0;
    quiet = true;
    silent = 0;
    for (int s = 0; s < numStrings; ++s)
        gate[static_cast<std::size_t> (s)] = gateTarget[static_cast<std::size_t> (s)];
}

void Strings::setTuning (const Key& key, float decay, const int* chordPcs, int chordCount) noexcept
{
    decay = std::isfinite (decay) ? std::clamp (decay, 0.0f, 1.0f) : 0.5f;
    const bool newKey = key.rootPc != keySetting.rootPc || key.mode != keySetting.mode;
    if (newKey || std::abs (decay - decaySetting) > 1.0e-3f)
    {
        keySetting = key;
        decaySetting = decay;
        retune();
        if (newKey)
        {
            // (other strings now: they start afresh, none holding another note's energy)
            for (Mode& m : modes)
                m.y1 = m.y2 = 0.0;
        }
    }
    for (int s = 0; s < numStrings; ++s)
    {
        bool on = chordCount <= 0 || chordPcs == nullptr;
        for (int c = 0; c < chordCount && ! on; ++c)
            on = chordPcs[c] == pcOf[static_cast<std::size_t> (s)];
        gateTarget[static_cast<std::size_t> (s)] = on ? 1.0f : 0.0f;
        if (quiet)
            gate[static_cast<std::size_t> (s)] = gateTarget[static_cast<std::size_t> (s)];  // (nothing ringing: the chord's strings at once)
    }
}

void Strings::retune() noexcept
{
    // Every note of the key from E2 (40) to E6 (88); higher partials and strings die sooner.
    // (0 .. 1 -> 0.3 .. 3 times, 1 at 0.5: a power of 10 over the range)
    const double times = std::pow (10.0, static_cast<double> (decaySetting) - 0.5);
    numStrings = 0;
    for (int midi = 40; midi <= 88 && numStrings < maxStrings; ++midi)
    {
        const int pc = ((midi % 12) + 12) % 12;
        if (! keySetting.contains (pc))
            continue;
        const int s = numStrings++;
        pcOf[static_cast<std::size_t> (s)] = pc;
        const double f0 = 440.0 * std::exp2 ((midi - 69) / 12.0);
        const double place = std::fmod (static_cast<double> (s) * 0.618, 1.0) * 1.4 - 0.7;  // (left .. right, as the demo's)
        const double angle = (place + 1.0) * twoPi / 8.0;
        panL[static_cast<std::size_t> (s)] = static_cast<float> (std::cos (angle) * std::sqrt (2.0));
        panR[static_cast<std::size_t> (s)] = static_cast<float> (std::sin (angle) * std::sqrt (2.0));
        for (int k = 1; k <= partials; ++k)
        {
            Mode& m = modes[static_cast<std::size_t> (s * partials + k - 1)];
            const double fk = k * f0;
            if (fk > 0.42 * sampleRate)
            {
                m.a1 = m.a2 = m.gain = 0.0;
                continue;
            }
            const double t60 = 3.0 * std::pow (f0 / 220.0, -0.35) / std::pow (static_cast<double> (k), 0.6) * times;
            const double r = std::pow (10.0, -3.0 / (sampleRate * t60));
            const double w = twoPi * fk / sampleRate;
            m.a1 = 2.0 * r * std::cos (w);
            m.a2 = r * r;
            m.gain = (1.0 - r) / k;
        }
    }
}

void Strings::process (const float* inLeft, const float* inRight, float* outLeft, float* outRight, int count) noexcept
{
    for (int i = 0; i < count; ++i)
    {
        const double x = 0.5 * ((inLeft != nullptr ? inLeft[i] : 0.0f) + (inRight != nullptr ? inRight[i] : 0.0f));
        if (std::abs (x) > 1.0e-9f)
        {
            quiet = false;
            silent = 0;
        }
        else if (quiet)
            continue;
        else
            ++silent;
        double l = 0.0, r = 0.0, loudest = 0.0;
        const double drive = x - x2;
        for (int s = 0; s < numStrings; ++s)
        {
            float& g = gate[static_cast<std::size_t> (s)];
            const float target = gateTarget[static_cast<std::size_t> (s)];
            if (g != target)
                g = g < target ? std::min (target, g + gateStep) : std::max (target, g - gateStep);
            const double in = drive * g;
            double sum = 0.0;
            for (int k = 0; k < partials; ++k)
            {
                Mode& m = modes[static_cast<std::size_t> (s * partials + k)];
                const double y = m.gain * in + m.a1 * m.y1 - m.a2 * m.y2;
                m.y2 = m.y1;
                m.y1 = y;
                sum += y;
            }
            l += sum * panL[static_cast<std::size_t> (s)];
            r += sum * panR[static_cast<std::size_t> (s)];
            loudest = std::max (loudest, std::abs (sum));
        }
        x2 = x1;
        x1 = x;
        outLeft[i] += static_cast<float> (l) * levelGain;
        outRight[i] += static_cast<float> (r) * levelGain;
        // (nothing in for a second and nothing ringing above about -120 dB: quiet)
        if (silent > sampleRate && loudest < 1.0e-6f)
        {
            quiet = true;
            for (Mode& m : modes)
                m.y1 = m.y2 = 0.0;
            x1 = x2 = 0.0;
        }
    }
}

} // namespace gss::dsp
