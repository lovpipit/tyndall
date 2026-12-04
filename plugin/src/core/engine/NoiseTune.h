#pragma once

// Tune noise (2026-11-26, the user: "even with Noise snap at full I can hardly hear it follow the
// MIDI in; I need it more obvious, the attacks into key too"). Noise snap moves each region of the
// unpitched share by a fraction of a semitone, which leaves noise noise. Tuning it rings it on
// notes instead: a comb over the spectrum with a tooth on every note of a set of pitch classes
// (the chord snapped to, else the key's scale), in every octave; between the teeth it is taken
// away. What is left is pitched: the notes of the chord.
// - The unpitched share (LayerStream, TileEngine): each frame's spectrum times the comb (an
//   amplitude per bin, Comb), after its moves, before it is added to the pitched share.
// - The attacks (dsp::AttackTune): a bank of narrow band-passes on the same notes.
// Strength s: (1 - s) + s x the teeth; the teeth made up so that white noise over 150 Hz .. 8 kHz
// comes out about as loud as it went in (at most +12 dB). Below 60 Hz nothing is taken (a comb
// there is wider than the notes).
// Comb: prepare() allocates (each bin's pitch and tooth width, once); setNotes() works the teeth
// out again only for another set of notes (a table for the Gaussian: no exp, no log, a few
// microseconds), blend() for another strength is a multiply-add a bin. Real-time safe but prepare.

#include "core/Scale.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace gss::noisetune
{

// The pitch classes of a key's scale (bits, C = bit 0).
inline std::uint16_t scalePcs (const Key& key) noexcept
{
    std::uint16_t pcs = 0;
    for (const int i : key.intervals())
        pcs = static_cast<std::uint16_t> (pcs | (1u << (((key.rootPc + i) % 12 + 12) % 12)));
    return pcs;
}

class Comb
{
public:
    // For numBins bins of binHz each. Allocates.
    void prepare (int numBins, double binHz)
    {
        bins = std::max (0, numBins);
        hzPerBin = binHz > 0.0 && std::isfinite (binHz) ? binHz : 0.0;
        pitch.assign (static_cast<std::size_t> (bins), -1.0f);
        invWidth.assign (static_cast<std::size_t> (bins), 0.0f);
        teeth.assign (static_cast<std::size_t> (bins), 1.0f);
        for (int b = 0; b < bins; ++b)
        {
            const double hz = b * hzPerBin;
            if (hz < 60.0)
                continue;  // (never taken)
            const double binSemis = 12.0 * std::log2 ((hz + hzPerBin) / hz);
            pitch[static_cast<std::size_t> (b)] = static_cast<float> (std::fmod (69.0 + 12.0 * std::log2 (hz / 440.0), 12.0));
            invWidth[static_cast<std::size_t> (b)] = static_cast<float> (1.0 / std::max (0.3, 0.6 * binSemis));  // (a third of a semitone; no narrower than the bins show)
        }
        for (int i = 0; i < gaussSize; ++i)
        {
            const double u = gaussEnd * i / (gaussSize - 1);
            gauss[static_cast<std::size_t> (i)] = static_cast<float> (std::exp (-0.5 * u * u));
        }
        notes = 0;
        makeUp = 1.0f;
    }

    bool prepared() const noexcept { return bins > 0 && hzPerBin > 0.0; }
    int size() const noexcept { return bins; }

    // The teeth for this set of pitch classes (nothing done for the same set again).
    void setNotes (std::uint16_t pcs) noexcept
    {
        pcs = static_cast<std::uint16_t> (pcs & 0x0fffu);
        if (pcs == notes || ! prepared())
            return;
        notes = pcs;
        if (pcs == 0u)
        {
            std::fill (teeth.begin(), teeth.end(), 1.0f);
            makeUp = 1.0f;
            return;
        }
        // Each position within the octave (a tenth of a semitone): how far to the nearest note.
        std::array<float, 120> nearest {};
        for (int i = 0; i < 120; ++i)
        {
            float d = 6.0f;
            for (int pc = 0; pc < 12; ++pc)
                if (((pcs >> pc) & 1u) != 0u)
                {
                    const float x = std::abs (0.1f * static_cast<float> (i) - static_cast<float> (pc));
                    d = std::min (d, std::min (x, 12.0f - x));
                }
            nearest[static_cast<std::size_t> (i)] = d;
        }
        double sum = 0.0;
        int counted = 0;
        for (int b = 0; b < bins; ++b)
        {
            const auto i = static_cast<std::size_t> (b);
            if (pitch[i] < 0.0f)
            {
                teeth[i] = 1.0f;
                continue;
            }
            // (the distance between the tenths either side, linearly)
            const float at = pitch[i] * 10.0f;
            const int lo = std::clamp (static_cast<int> (at), 0, 119);
            const float f = at - static_cast<float> (lo);
            const float d = nearest[static_cast<std::size_t> (lo)] * (1.0f - f) + nearest[static_cast<std::size_t> ((lo + 1) % 120)] * f;
            const float u = d * invWidth[i] * (static_cast<float> (gaussSize - 1) / gaussEnd);
            const float peak = u >= static_cast<float> (gaussSize - 1) ? 0.0f : gauss[static_cast<std::size_t> (u)];
            teeth[i] = peak;
            const double hz = b * hzPerBin;
            if (hz >= 150.0 && hz <= 8000.0)
            {
                sum += static_cast<double> (peak) * peak;
                ++counted;
            }
        }
        // (made up: white noise over 150 Hz .. 8 kHz as loud through the teeth as without them)
        makeUp = counted > 0 && sum > 0.0 ? static_cast<float> (std::clamp (std::sqrt (counted / sum), 1.0, 4.0)) : 1.0f;
    }

    // The comb at this strength into mask (size() amplitudes). True if it does anything.
    bool blend (float* mask, float strength) const noexcept
    {
        strength = std::isfinite (strength) ? std::clamp (strength, 0.0f, 1.0f) : 0.0f;
        if (mask == nullptr || ! prepared() || strength <= 0.0f || notes == 0u)
            return false;
        const float dry = 1.0f - strength, wet = strength * makeUp;
        for (int b = 0; b < bins; ++b)
        {
            const auto i = static_cast<std::size_t> (b);
            mask[i] = pitch[i] < 0.0f ? 1.0f : dry + wet * teeth[i];
        }
        return true;
    }

private:
    static constexpr int gaussSize = 256;
    static constexpr float gaussEnd = 4.0f;  // (four widths out: nothing)
    std::array<float, gaussSize> gauss {};
    std::vector<float> pitch, invWidth, teeth;  // (pitch: within the octave, 0 .. 12; -1 below 60 Hz)
    int bins = 0;
    double hzPerBin = 0.0;
    std::uint16_t notes = 0;
    float makeUp = 1.0f;
};

} // namespace gss::noisetune
